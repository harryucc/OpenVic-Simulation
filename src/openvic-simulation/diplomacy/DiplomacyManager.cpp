#include "DiplomacyManager.hpp"

#include <algorithm>
#include <span>

#include "openvic-simulation/core/random/RandomGenerator.hpp"
#include "openvic-simulation/country/CountryInstance.hpp"
#include "openvic-simulation/defines/CountryDefines.hpp"
#include "openvic-simulation/defines/DiplomacyDefines.hpp"
#include "openvic-simulation/DefinitionManager.hpp"
#include "openvic-simulation/InstanceManager.hpp"
#include "openvic-simulation/map/ProvinceInstance.hpp"
#include "openvic-simulation/map/State.hpp"

using namespace OpenVic;

using enum diplomatic_action_t;
using OpinionType = CountryRelationManager::OpinionType;

// The numbers below are our own, as Victoria 2 has no deals like these
static constexpr int32_t DAYS_PER_YEAR = 365;
// Below this nobody does anything for the other
static constexpr int32_t MIN_DEAL_RELATION = -50;
static constexpr int32_t MIN_ALLIANCE_RELATION = -25;
static constexpr int32_t MAX_ALLY_INFAMY = 25;
// Years of what a state brings in
static constexpr int32_t STATE_VALUE_YEARS = 5;
// Nobody lends more than this many years of what the borrower earns
static constexpr int32_t MAX_DEBT_YEARS = 2;
// What an AI country keeps in its treasury, in days of spending
static constexpr int32_t RESERVE_DAYS = 30;
static constexpr int32_t DEFAULT_JUSTIFICATION_DAYS = 300;

static fixed_point_t get_percentage(CountryInstance const& country, CountryInstance const& other) {
	return fixed_point_t { country.get_relations_with(other) } / 100;
}

DiplomacyManager::DiplomacyManager(InstanceManager& new_instance_manager, DefinitionManager const& definition_manager)
	: instance_manager { new_instance_manager },
	country_defines { definition_manager.get_define_manager().get_country_defines() },
	defines { definition_manager.get_define_manager().get_diplomacy_defines() },
	modifier_effect_cache { definition_manager.get_modifier_manager().get_modifier_effect_cache() } {}

void DiplomacyManager::setup_new_game() {
	static constexpr int32_t STARTING_POINTS = 2;
	for (CountryInstance& country : instance_manager.get_country_instance_manager().get_country_instances()) {
		country.change_diplomatic_points(STARTING_POINTS);
	}
}

// Values

fixed_point_t DiplomacyManager::get_daily_revenue(CountryInstance const& country) const {
	// Taxes on half of the income would be a lot, but the income also shows how rich the country is
	fixed_point_t income = 0;
	for (auto const& [pop_type, taxable_income] : country.get_taxable_income_by_pop_type()) {
		income += taxable_income;
	}
	// Before the first day, and for countries where nobody earns anything
	const fixed_point_t minimum = fixed_point_t::_1 + fixed_point_t { static_cast<int32_t>(type_safe::get(country.get_total_population()) / 50000) };
	return std::max(income / 4, minimum);
}

fixed_point_t DiplomacyManager::get_debt(CountryInstance const& country) const {
	fixed_point_t debt = 0;
	for (Loan const& loan : loans) {
		if (loan.borrower.get() == country) {
			debt += loan.remaining;
		}
	}
	return debt;
}

State const* DiplomacyManager::get_state(deal_item_t const& item) const {
	ProvinceInstance const* const province =
		instance_manager.get_map_instance().get_province_instance_by_index(item.province);
	return province != nullptr ? province->get_state() : nullptr;
}

fixed_point_t DiplomacyManager::get_state_value(
	CountryInstance const& country, State const& state, const bool is_owner
) const {
	CountryInstance const* const owner = state.get_owner();
	if (owner == nullptr) {
		return 0;
	}
	const int64_t owner_population = std::max<int64_t>(type_safe::get(owner->get_total_population()), 1);
	const int64_t per_mille = type_safe::get(state.get_total_population()) * 1000 / owner_population;
	// Empty land is worth something too
	const fixed_point_t share = fixed_point_t { static_cast<int32_t>(std::max<int64_t>(per_mille, 2)) } / 1000;
	fixed_point_t value = get_daily_revenue(*owner) * share * (STATE_VALUE_YEARS * DAYS_PER_YEAR);

	const bool has_core = std::any_of(
		state.get_provinces().begin(), state.get_provinces().end(), [&country](ProvinceInstance const& province) -> bool {
			return std::any_of(
				province.get_cores().begin(), province.get_cores().end(),
				[&country](CountryInstance const* core) -> bool { return core == &country; }
			);
		}
	);
	if (has_core) {
		value *= is_owner && !state.is_colonial_state() ? 3 : 2;
	} else if (!is_owner && !instance_manager.get_war_manager().is_in_reach(
		country, *owner, war_demand_t::TAKE_STATE, &state
	)) {
		value /= 3;
	}
	return value;
}

fixed_point_t DiplomacyManager::get_alliance_value(CountryInstance const& country, CountryInstance const& other) const {
	// In percent of how much they would like it, more than 0 is a yes
	fixed_point_t interest = fixed_point_t { country.get_relations_with(other) } - 50;

	fixed_point_t own_power = 1, other_power = 1;
	own_power += const_cast<CountryInstance&>(country).military_power.get_untracked();
	other_power += const_cast<CountryInstance&>(other).military_power.get_untracked();
	interest += std::min<fixed_point_t>(other_power * 25 / own_power, 50);

	for (CountryInstance const& enemy : country.get_war_enemies()) {
		if (other.is_at_war_with(enemy)) {
			interest += 50;
			break;
		}
	}
	for (CountryInstance const& third : instance_manager.get_country_instance_manager().get_country_instances()) {
		if (country.has_alliance_with(third)) {
			// Every ally is a war that somebody else may start, above all when that is a war against a friend
			interest -= other.is_at_war_with(third) ? 100 : 15;
		}
	}
	interest -= other.get_infamy_untracked() * 2;
	return interest * get_daily_revenue(country) * 2;
}

// Actions

fixed_point_t DiplomacyManager::get_points_cost(const diplomatic_action_t action) const {
	switch (action) {
	case FORM_ALLIANCE:             return defines.get_alliance_diplomatic_cost();
	case END_ALLIANCE:              return defines.get_cancelalliance_diplomatic_cost();
	case CALL_ALLY:                 return defines.get_callally_diplomatic_cost();
	case ASK_MILITARY_ACCESS:       return defines.get_askmilaccess_diplomatic_cost();
	case END_ASKED_MILITARY_ACCESS: return defines.get_cancelaskmilaccess_diplomatic_cost();
	case GIVE_MILITARY_ACCESS:      return defines.get_givemilaccess_diplomatic_cost();
	case END_GIVEN_MILITARY_ACCESS: return defines.get_cancelgivemilaccess_diplomatic_cost();
	case INCREASE_RELATIONS:        return defines.get_increaserelation_diplomatic_cost();
	case DECREASE_RELATIONS:        return defines.get_decreaserelation_diplomatic_cost();
	case GIVE_WAR_SUBSIDIES:        return defines.get_warsubsidy_diplomatic_cost();
	case END_WAR_SUBSIDIES:         return defines.get_cancelwarsubsidy_diplomatic_cost();
	default:                        return 0;
	}
}

fixed_point_t DiplomacyManager::get_influence_cost(const diplomatic_action_t action) const {
	switch (action) {
	case DISCREDIT:          return defines.get_discredit_influence_cost();
	case EXPEL_ADVISORS:     return defines.get_expeladvisors_influence_cost();
	case BAN_EMBASSY:        return defines.get_banembassy_influence_cost();
	case INCREASE_OPINION:   return defines.get_increaseopinion_influence_cost();
	case DECREASE_OPINION:   return defines.get_decreaseopinion_influence_cost();
	case ADD_TO_SPHERE:      return defines.get_addtosphere_influence_cost();
	case REMOVE_FROM_SPHERE: return defines.get_removefromsphere_influence_cost();
	default:                 return 0;
	}
}

// For actions against a rival, this is the relation with the rival
fixed_point_t DiplomacyManager::get_relation_change(const diplomatic_action_t action) const {
	switch (action) {
	case FORM_ALLIANCE:             return defines.get_alliance_relation_on_accept();
	case END_ALLIANCE:              return defines.get_cancelalliance_relation_on_accept();
	case CALL_ALLY:                 return defines.get_callally_relation_on_accept();
	case ASK_MILITARY_ACCESS:       return defines.get_askmilaccess_relation_on_accept();
	case END_ASKED_MILITARY_ACCESS: return defines.get_cancelaskmilaccess_relation_on_accept();
	case GIVE_MILITARY_ACCESS:      return defines.get_givemilaccess_relation_on_accept();
	case END_GIVEN_MILITARY_ACCESS: return defines.get_cancelgivemilaccess_relation_on_accept();
	case INCREASE_RELATIONS:        return defines.get_increaserelation_relation_on_accept();
	case DECREASE_RELATIONS:        return defines.get_decreaserelation_relation_on_accept();
	case GIVE_WAR_SUBSIDIES:        return defines.get_warsubsidy_relation_on_accept();
	case END_WAR_SUBSIDIES:         return defines.get_cancelwarsubsidy_relation_on_accept();
	case DISCREDIT:                 return defines.get_discredit_relation_on_accept();
	case EXPEL_ADVISORS:            return defines.get_expeladvisors_relation_on_accept();
	case BAN_EMBASSY:               return defines.get_banembassy_relation_on_accept();
	case INCREASE_OPINION:          return defines.get_increaseopinion_relation_on_accept();
	case DECREASE_OPINION:          return defines.get_decreaseopinion_relation_on_accept();
	case ADD_TO_SPHERE:             return defines.get_addtosphere_relation_on_accept();
	case REMOVE_FROM_SPHERE:        return defines.get_removefromsphere_relation_on_accept();
	default:                        return 0;
	}
}

deal_t DiplomacyManager::get_deal_of(const diplomatic_action_t action) {
	deal_t deal;
	switch (action) {
	case FORM_ALLIANCE:
		deal.wanted[0].type = deal_item_type_t::ALLIANCE;
		break;
	case ASK_MILITARY_ACCESS:
		deal.wanted[0].type = deal_item_type_t::MILITARY_ACCESS;
		break;
	case GIVE_MILITARY_ACCESS:
		deal.given[0].type = deal_item_type_t::MILITARY_ACCESS;
		break;
	default:
		break;
	}
	return deal;
}

diplomatic_obstacle_t DiplomacyManager::get_obstacle(
	const diplomatic_action_t action, CountryInstance const& country, CountryInstance const& target,
	CountryInstance const* const rival
) const {
	using enum diplomatic_obstacle_t;

	if (country == target || !country.exists() || !target.exists() || country.is_rebel_country()
		|| target.is_rebel_country()) {
		return NO_SUCH_COUNTRY;
	}
	const bool is_at_war = country.is_at_war_with(target);
	const int32_t relation = country.get_relations_with(target);
	const OpinionType opinion = target.get_opinion_of(country);
	CountryInstance const* const sphere_owner = target.get_sphere_owner_untracked();

	switch (action) {
	case FORM_ALLIANCE:
		if (country.has_alliance_with(target)) {
			return ALREADY_DONE;
		}
		break;
	case END_ALLIANCE:
		if (!country.has_alliance_with(target)) {
			return NOTHING_TO_END;
		}
		break;
	case CALL_ALLY:
		if (!country.has_alliance_with(target)) {
			return NOTHING_TO_END;
		}
		if (!instance_manager.get_war_manager().can_call_ally(country, target)) {
			return NO_COMMON_WAR;
		}
		break;
	case ASK_MILITARY_ACCESS:
		if (country.has_military_access_to(target)) {
			return ALREADY_DONE;
		}
		break;
	case END_ASKED_MILITARY_ACCESS:
		if (!country.has_military_access_to(target)) {
			return NOTHING_TO_END;
		}
		break;
	case GIVE_MILITARY_ACCESS:
		if (target.has_military_access_to(country)) {
			return ALREADY_DONE;
		}
		break;
	case END_GIVEN_MILITARY_ACCESS:
		if (!target.has_military_access_to(country)) {
			return NOTHING_TO_END;
		}
		break;
	case INCREASE_RELATIONS:
		if (relation >= CountryRelationManager::MAX_RELATION) {
			return RELATIONS_AT_LIMIT;
		}
		break;
	case DECREASE_RELATIONS:
		if (relation <= CountryRelationManager::MIN_RELATION) {
			return RELATIONS_AT_LIMIT;
		}
		break;
	case GIVE_WAR_SUBSIDIES:
		if (country.is_sending_war_subsidy_to(target)) {
			return ALREADY_DONE;
		}
		if (!is_at_war && !target.is_at_war()) {
			return NOT_AT_WAR;
		}
		break;
	case END_WAR_SUBSIDIES:
		if (!country.is_sending_war_subsidy_to(target)) {
			return NOTHING_TO_END;
		}
		break;
	case COMMAND_UNITS:
		if (country.is_commanding_units(target)) {
			return ALREADY_DONE;
		}
		if (!country.is_war_ally_of(target)) {
			return NO_COMMON_WAR;
		}
		if (!target.is_ai() || (relation < 0
			&& !instance_manager.get_war_manager().are_overlord_and_subject(country, target))) {
			return REFUSED;
		}
		break;
	case END_COMMAND_UNITS:
		if (!country.is_commanding_units(target)) {
			return NOTHING_TO_END;
		}
		break;
	default:
		// Influence
		if (!country.is_great_power()) {
			return NOT_GREAT_POWER;
		}
		if (target.is_great_power()) {
			return TARGET_IS_GREAT_POWER;
		}
		break;
	}
	if (is_at_war) {
		return AT_WAR;
	}
	if (needs_rival(action) && (rival == nullptr || *rival == country || *rival == target || !rival->exists())) {
		return NO_SUCH_COUNTRY;
	}
	const Date today = instance_manager.get_today();
	const std::optional<Date> banned_until = country.get_embass_banned_from_date(target);
	if (get_influence_cost(action) > 0 && banned_until.has_value() && *banned_until > today) {
		return EMBASSY_BANNED;
	}

	switch (action) {
	case DISCREDIT: {
		const std::optional<Date> until = rival->get_decredited_from_date(target);
		if (until.has_value() && *until > today) {
			return ALREADY_DONE;
		}
		break;
	}
	case BAN_EMBASSY: {
		const std::optional<Date> until = rival->get_embass_banned_from_date(target);
		if (until.has_value() && *until > today) {
			return ALREADY_DONE;
		}
		break;
	}
	case EXPEL_ADVISORS:
		if (rival->get_influence_with(target) <= 0) {
			return NO_INFLUENCE_THERE;
		}
		break;
	case INCREASE_OPINION:
		if (opinion >= OpinionType::Friendly) {
			return OPINION_AT_LIMIT;
		}
		break;
	case DECREASE_OPINION:
		if (sphere_owner == rival) {
			return IN_OTHER_SPHERE;
		}
		if (target.get_opinion_of(*rival) <= OpinionType::Hostile) {
			return OPINION_AT_LIMIT;
		}
		break;
	case ADD_TO_SPHERE:
		if (sphere_owner == &country) {
			return ALREADY_DONE;
		}
		if (sphere_owner != nullptr) {
			return IN_OTHER_SPHERE;
		}
		if (opinion < OpinionType::Friendly) {
			return OPINION_TOO_LOW;
		}
		break;
	case REMOVE_FROM_SPHERE:
		if (sphere_owner == nullptr) {
			return NOT_IN_SPHERE;
		}
		if (sphere_owner != &country && opinion < OpinionType::Friendly) {
			return OPINION_TOO_LOW;
		}
		break;
	default:
		break;
	}

	if (country.get_diplomatic_points() < get_points_cost(action)) {
		return NOT_ENOUGH_POINTS;
	}
	if (country.get_influence_with(target) < get_influence_cost(action)) {
		return NOT_ENOUGH_INFLUENCE;
	}
	if (const deal_t deal = get_deal_of(action); deal != deal_t {}) {
		if (evaluate_deal(country, target, deal).answer != deal_answer_t::ACCEPTED) {
			return REFUSED;
		}
	}
	if (action == CALL_ALLY && (!target.is_ai() || relation < MIN_ALLIANCE_RELATION)) {
		return REFUSED;
	}
	return NONE;
}

bool DiplomacyManager::act(
	const diplomatic_action_t action, CountryInstance& country, CountryInstance& target, CountryInstance* const rival
) {
	if (get_obstacle(action, country, target, rival) != diplomatic_obstacle_t::NONE) {
		return false;
	}
	country.change_diplomatic_points(-get_points_cost(action));
	country.set_influence_with(target, country.get_influence_with(target) - get_influence_cost(action));

	const Date today = instance_manager.get_today();
	CountryInstance* annoyed = &target;
	switch (action) {
	case FORM_ALLIANCE:             country.set_alliance_with(target, true); break;
	case END_ALLIANCE:              country.set_alliance_with(target, false); break;
	case CALL_ALLY:                 instance_manager.get_war_manager().call_ally(country, target); break;
	case ASK_MILITARY_ACCESS:       country.set_military_access_to(target, true); break;
	case END_ASKED_MILITARY_ACCESS: country.set_military_access_to(target, false); break;
	case GIVE_MILITARY_ACCESS:      target.set_military_access_to(country, true); break;
	case END_GIVEN_MILITARY_ACCESS: target.set_military_access_to(country, false); break;
	case GIVE_WAR_SUBSIDIES:        country.set_sending_war_subsidy_to(target, true); break;
	case END_WAR_SUBSIDIES:         country.set_sending_war_subsidy_to(target, false); break;
	case COMMAND_UNITS:             country.set_commanding_units(target, true); break;
	case END_COMMAND_UNITS:         country.set_commanding_units(target, false); break;
	case DISCREDIT:
		rival->set_discredited_from(target, today + defines.get_discredit_days());
		annoyed = rival;
		break;
	case EXPEL_ADVISORS:
		rival->set_influence_with(target, 0);
		annoyed = rival;
		break;
	case BAN_EMBASSY:
		rival->set_embassy_banned_from(target, today + defines.get_banembassy_days());
		annoyed = rival;
		break;
	case INCREASE_OPINION:
		target.increase_opinion_of(country);
		break;
	case DECREASE_OPINION:
		target.decrease_opinion_of(*rival);
		annoyed = rival;
		break;
	case ADD_TO_SPHERE:
		target.set_opinion_of(country, OpinionType::Sphere);
		break;
	case REMOVE_FROM_SPHERE: {
		CountryInstance* const owner = const_cast<CountryInstance*>(target.get_sphere_owner_untracked());
		target.set_opinion_of(*owner, OpinionType::Friendly);
		if (owner == &country) {
			// Nobody else minds, but it looks weak
			country.change_prestige(-defines.get_removefromsphere_prestige_cost());
			country.change_infamy(defines.get_removefromsphere_infamy_cost());
		} else {
			annoyed = owner;
		}
		break;
	}
	case INCREASE_RELATIONS:
	case DECREASE_RELATIONS:
		break;
	}
	annoyed->change_relations_with(country, get_relation_change(action).truncate<int32_t>());
	return true;
}

// Influence

bool DiplomacyManager::set_influence_priority(CountryInstance& country, CountryInstance& target, const uint8_t priority) {
	if (country == target || priority > MAX_INFLUENCE_PRIORITY || !country.is_great_power()
		|| (priority > 0 && target.is_great_power())) {
		return false;
	}
	if (country.get_influence_priority_with(target) == priority) {
		return false;
	}
	country.set_influence_priority_with(target, priority);
	return true;
}

fixed_point_t DiplomacyManager::get_influence_gain(CountryInstance const& country, CountryInstance const& target) const {
	const int32_t priority = country.get_influence_priority_with(target);
	const Date today = instance_manager.get_today();
	const std::optional<Date> banned_until = country.get_embass_banned_from_date(target);
	if (priority <= 0 || !country.is_great_power() || !target.exists() || target.is_great_power()
		|| country.is_at_war_with(target) || (banned_until.has_value() && *banned_until > today)) {
		return 0;
	}
	int32_t priority_sum = 0;
	for (CountryInstance const& other : instance_manager.get_country_instance_manager().get_country_instances()) {
		if (other.exists() && !other.is_great_power()) {
			priority_sum += country.get_influence_priority_with(other);
		}
	}

	fixed_point_t factor = 1 + get_percentage(country, target) / 4;
	if (country.is_neighbour(target)) {
		factor += defines.get_neighbour_bonus_influence_percent();
	}
	const auto get_continent = [](CountryInstance const& of) -> Continent const* {
		return of.get_capital() != nullptr ? of.get_capital()->province_definition.get_continent() : nullptr;
	};
	if (get_continent(country) != get_continent(target)) {
		factor += defines.get_other_continent_bonus_influence_percent();
	}
	factor = std::clamp(factor, fixed_point_t::_0_10, fixed_point_t { 3 });
	const std::optional<Date> discredited_until = country.get_decredited_from_date(target);
	if (discredited_until.has_value() && *discredited_until > today) {
		factor *= std::clamp(defines.get_discredit_influence_gain_factor(), fixed_point_t::_0, fixed_point_t::_1);
	}

	const fixed_point_t daily_influence = std::max<fixed_point_t>(
		(country_defines.get_base_greatpower_daily_influence()
			+ country.get_modifier_effect_value(*modifier_effect_cache.get_influence()))
			* (1 + country.get_modifier_effect_value(*modifier_effect_cache.get_influence_modifier())),
		0
	);
	return daily_influence * factor * priority / priority_sum;
}

void DiplomacyManager::tick_influence(CountryInstance& country) {
	const fixed_point_t max_influence =
		defines.get_max_influence() > 0 ? defines.get_max_influence() : fixed_point_t { 100 };
	for (CountryInstance& target : instance_manager.get_country_instance_manager().get_country_instances()) {
		if (country.get_influence_priority_with(target) == 0) {
			continue;
		}
		if (const fixed_point_t gain = get_influence_gain(country, target); gain > 0) {
			country.set_influence_with(target, std::min(country.get_influence_with(target) + gain, max_influence));
		}
	}
}

// Deals

deal_answer_t DiplomacyManager::check_items(
	CountryInstance const& giver, CountryInstance const& receiver, deal_t::items_t const& items
) const {
	using enum deal_answer_t;

	fixed_point_t money = 0;
	for (size_t index = 0; index < items.size(); ++index) {
		deal_item_t const& item = items[index];
		switch (item.type) {
		case deal_item_type_t::NONE:
			continue;
		case deal_item_type_t::MONEY:
		case deal_item_type_t::LOAN:
			if (item.amount <= 0) {
				return INVALID;
			}
			money += item.amount;
			break;
		case deal_item_type_t::STATE: {
			State const* const state = get_state(item);
			if (state == nullptr
				|| instance_manager.get_war_manager().get_demand_obstacle(receiver, giver, war_demand_t::TAKE_STATE, state)
					!= war_obstacle_t::NONE) {
				return INVALID;
			}
			for (ProvinceInstance const& province : state->get_provinces()) {
				if (province.get_owner() != &giver || province.get_controller() != &giver) {
					return INVALID;
				}
			}
			break;
		}
		case deal_item_type_t::MILITARY_ACCESS:
			if (receiver.has_military_access_to(giver)) {
				return INVALID;
			}
			break;
		case deal_item_type_t::ALLIANCE:
			if (giver.has_alliance_with(receiver)) {
				return INVALID;
			}
			break;
		}
		// The same thing can only be given once
		for (size_t other_index = 0; other_index < index; ++other_index) {
			deal_item_t const& other = items[other_index];
			if (other.type == item.type
				&& (item.type != deal_item_type_t::STATE || get_state(other) == get_state(item))) {
				return INVALID;
			}
		}
	}
	if (money > giver.get_cash_stockpile().load()) {
		return RECEIVER_CANT_PAY; // The caller knows which of the two it is
	}
	return ACCEPTED;
}

fixed_point_t DiplomacyManager::get_points_cost(deal_t const& deal) const {
	fixed_point_t cost = 0;
	for (deal_item_t const& item : deal.given) {
		if (item.type == deal_item_type_t::MILITARY_ACCESS) {
			cost += get_points_cost(GIVE_MILITARY_ACCESS);
		} else if (item.type == deal_item_type_t::ALLIANCE) {
			cost += get_points_cost(FORM_ALLIANCE);
		}
	}
	for (deal_item_t const& item : deal.wanted) {
		if (item.type == deal_item_type_t::MILITARY_ACCESS) {
			cost += get_points_cost(ASK_MILITARY_ACCESS);
		} else if (item.type == deal_item_type_t::ALLIANCE) {
			cost += get_points_cost(FORM_ALLIANCE);
		}
	}
	return cost;
}

deal_evaluation_t DiplomacyManager::evaluate_deal(
	CountryInstance const& sender, CountryInstance const& receiver, deal_t const& deal
) const {
	using enum deal_answer_t;

	if (deal == deal_t {} || sender == receiver || !sender.exists() || !receiver.exists() || sender.is_rebel_country()
		|| receiver.is_rebel_country()) {
		return { INVALID };
	}
	const auto has_alliance = [](deal_t::items_t const& items) -> bool {
		return std::any_of(items.begin(), items.end(), [](deal_item_t const& item) -> bool {
			return item.type == deal_item_type_t::ALLIANCE;
		});
	};
	const bool includes_alliance = has_alliance(deal.given) || has_alliance(deal.wanted);
	if (has_alliance(deal.given) && has_alliance(deal.wanted)) {
		return { INVALID };
	}
	if (sender.is_at_war_with(receiver)) {
		return { AT_WAR };
	}
	if (const deal_answer_t answer = check_items(sender, receiver, deal.given); answer != ACCEPTED) {
		return { answer == RECEIVER_CANT_PAY ? SENDER_CANT_PAY : answer };
	}
	if (const deal_answer_t answer = check_items(receiver, sender, deal.wanted); answer != ACCEPTED) {
		return { answer };
	}
	if (sender.get_diplomatic_points() < get_points_cost(deal)) {
		return { NOT_ENOUGH_POINTS };
	}
	if (!receiver.is_ai()) {
		return { ASK_THE_PLAYER };
	}

	const int32_t relation = receiver.get_relations_with(sender);
	const bool wants_something = std::any_of(deal.wanted.begin(), deal.wanted.end(), [](deal_item_t const& item) -> bool {
		return item.type != deal_item_type_t::NONE;
	});
	if ((wants_something && relation <= MIN_DEAL_RELATION) || (includes_alliance && relation < MIN_ALLIANCE_RELATION)) {
		return { RELATIONS_TOO_BAD };
	}

	const fixed_point_t revenue = get_daily_revenue(receiver);
	const fixed_point_t reserve =
		const_cast<CountryInstance&>(receiver).projected_spending.get_untracked() * RESERVE_DAYS;
	const bool is_poor = receiver.get_cash_stockpile().load() < reserve;

	// What the deal is worth to the receiver, in money
	fixed_point_t gain = 0;
	fixed_point_t cost = 0;
	if (includes_alliance) {
		if (sender.get_infamy_untracked() >= MAX_ALLY_INFAMY
			|| instance_manager.get_war_manager().are_enemies_of_friends(receiver, sender)) {
			return { NEVER };
		}
		const fixed_point_t value = get_alliance_value(receiver, sender);
		(value > 0 ? gain : cost) += value.abs();
	}
	for (deal_item_t const& item : deal.given) {
		switch (item.type) {
		case deal_item_type_t::MONEY:
			gain += item.amount;
			break;
		case deal_item_type_t::LOAN:
			if (get_debt(receiver) + get_loan_repayment(item.amount) > revenue * (MAX_DEBT_YEARS * DAYS_PER_YEAR)) {
				return { TOO_MUCH_DEBT };
			}
			gain += item.amount * (is_poor ? fixed_point_t::_0_25 : fixed_point_t::_0_10);
			break;
		case deal_item_type_t::STATE:
			gain += get_state_value(receiver, *get_state(item), false);
			break;
		case deal_item_type_t::MILITARY_ACCESS:
			gain += revenue * 10;
			break;
		default:
			break;
		}
	}
	fixed_point_t spent_money = 0;
	for (deal_item_t const& item : deal.wanted) {
		switch (item.type) {
		case deal_item_type_t::MONEY:
			cost += item.amount;
			spent_money += item.amount;
			break;
		case deal_item_type_t::LOAN: {
			if (get_debt(sender) + get_loan_repayment(item.amount)
				> get_daily_revenue(sender) * (MAX_DEBT_YEARS * DAYS_PER_YEAR)) {
				return { TOO_MUCH_DEBT };
			}
			// The interest is a quarter, so friends are happy to lend and everyone else wants something on top
			const fixed_point_t risk = std::clamp<fixed_point_t>(
				fixed_point_t::_0_50 - fixed_point_t { relation } / 200, fixed_point_t::_0_10, fixed_point_t::_1
			);
			const fixed_point_t interest = get_loan_repayment(item.amount) - item.amount;
			const fixed_point_t value = interest - item.amount * risk;
			(value > 0 ? gain : cost) += value.abs();
			spent_money += item.amount;
			break;
		}
		case deal_item_type_t::STATE:
			cost += get_state_value(receiver, *get_state(item), true);
			break;
		case deal_item_type_t::MILITARY_ACCESS:
			// Free for good friends
			cost += revenue * 60 * std::max<fixed_point_t>(1 - fixed_point_t { relation } / 50, 0);
			break;
		default:
			break;
		}
	}
	if (spent_money > 0 && receiver.get_cash_stockpile().load() - spent_money < reserve) {
		return { RECEIVER_CANT_PAY };
	}

	// They give friends a better price, up to a fifth
	cost -= cost * std::clamp<fixed_point_t>(fixed_point_t { relation } / 1000, -fixed_point_t::_0_20, fixed_point_t::_0_20);
	if (gain >= cost) {
		return { ACCEPTED };
	}
	return { TOO_LITTLE, cost - gain };
}

void DiplomacyManager::hand_over(CountryInstance& giver, CountryInstance& receiver, deal_t::items_t const& items) {
	for (deal_item_t const& item : items) {
		switch (item.type) {
		case deal_item_type_t::NONE:
			break;
		case deal_item_type_t::LOAN: {
			const fixed_point_t repayment = get_loan_repayment(item.amount);
			loans.push_back({ giver, receiver, repayment, repayment / LOAN_DAYS });
			[[fallthrough]];
		}
		case deal_item_type_t::MONEY:
			giver.add_to_cash_stockpile(-item.amount);
			receiver.add_to_cash_stockpile(item.amount);
			break;
		case deal_item_type_t::STATE:
			for (ProvinceInstance& province : get_state(item)->get_provinces()) {
				province.set_owner(&receiver);
				province.set_controller(&receiver);
			}
			break;
		case deal_item_type_t::MILITARY_ACCESS:
			receiver.set_military_access_to(giver, true);
			break;
		case deal_item_type_t::ALLIANCE:
			giver.set_alliance_with(receiver, true);
			break;
		}
	}
}

bool DiplomacyManager::propose_deal(CountryInstance& sender, CountryInstance& receiver, deal_t const& deal) {
	static constexpr int32_t DEAL_RELATION_CHANGE = 5;
	static constexpr int32_t MAX_GIFT_RELATION_CHANGE = 50;

	if (evaluate_deal(sender, receiver, deal).answer != deal_answer_t::ACCEPTED) {
		return false;
	}
	sender.change_diplomatic_points(-get_points_cost(deal));

	int32_t relation_change = DEAL_RELATION_CHANGE;
	if (deal.wanted == deal_t::items_t {}) {
		// A gift, a month of what they earn is worth 10
		fixed_point_t value = 0;
		for (deal_item_t const& item : deal.given) {
			if (item.type == deal_item_type_t::MONEY) {
				value += item.amount;
			} else if (item.type == deal_item_type_t::STATE) {
				value += get_state_value(receiver, *get_state(item), false);
			}
		}
		const fixed_point_t months = std::min<fixed_point_t>(value / (get_daily_revenue(receiver) * 30), 5);
		relation_change = std::min((months * 10).truncate<int32_t>(), MAX_GIFT_RELATION_CHANGE);
	}

	// Land comes last, as checks and prices are about who owns it now
	hand_over(sender, receiver, deal.given);
	hand_over(receiver, sender, deal.wanted);
	receiver.change_relations_with(sender, relation_change);
	instance_manager.get_war_manager().update_scores();
	return true;
}

// Loans and subsidies

bool DiplomacyManager::repay_loans(CountryInstance& borrower, CountryInstance& lender) {
	bool has_paid = false;
	for (Loan& loan : loans) {
		if (loan.borrower.get() != borrower || loan.lender.get() != lender) {
			continue;
		}
		const fixed_point_t money = std::min(loan.remaining, borrower.get_cash_stockpile().load());
		if (money > 0) {
			borrower.add_to_cash_stockpile(-money);
			lender.add_to_cash_stockpile(money);
			loan.remaining -= money;
			has_paid = true;
		}
	}
	std::erase_if(loans, [](Loan const& loan) -> bool { return loan.remaining <= 0; });
	return has_paid;
}

void DiplomacyManager::tick_loans() {
	static constexpr int32_t DAYS_BETWEEN_COMPLAINTS = 30;
	static constexpr int32_t COMPLAINT_RELATION_CHANGE = -10;

	for (Loan& loan : loans) {
		CountryInstance& lender = loan.lender;
		CountryInstance& borrower = loan.borrower;
		// Nobody pays their enemy, the debt waits for the peace
		if (!lender.exists() || !borrower.exists() || lender.is_at_war_with(borrower)) {
			continue;
		}
		const fixed_point_t due = std::min(loan.daily_payment, loan.remaining);
		const fixed_point_t money = std::min(due, std::max<fixed_point_t>(borrower.get_cash_stockpile().load(), 0));
		if (money > 0) {
			borrower.add_to_cash_stockpile(-money);
			lender.add_to_cash_stockpile(money);
			loan.remaining -= money;
		}
		if (money < due && ++loan.missed_days % DAYS_BETWEEN_COMPLAINTS == 0) {
			lender.change_relations_with(borrower, COMPLAINT_RELATION_CHANGE);
		}
	}
	std::erase_if(loans, [](Loan const& loan) -> bool {
		return loan.remaining <= 0 || !loan.lender.get().exists() || !loan.borrower.get().exists();
	});
}

fixed_point_t DiplomacyManager::get_daily_war_subsidy(CountryInstance const& country) const {
	return get_daily_revenue(country)
		* std::clamp(defines.get_warsubsidies_percent(), fixed_point_t::_0_10 / 2, fixed_point_t::_0_50);
}

void DiplomacyManager::tick_subsidies(CountryInstance& country) {
	for (CountryInstance& target : instance_manager.get_country_instance_manager().get_country_instances()) {
		if (!country.is_sending_war_subsidy_to(target)) {
			continue;
		}
		if (!target.exists() || !target.is_at_war() || country.is_at_war_with(target)) {
			country.set_sending_war_subsidy_to(target, false);
			continue;
		}
		const fixed_point_t money = std::min(get_daily_war_subsidy(country), country.get_cash_stockpile().load());
		if (money > 0) {
			country.add_to_cash_stockpile(-money);
			target.add_to_cash_stockpile(money);
		}
	}
}

void DiplomacyManager::end_broken_treaties(CountryInstance& country) {
	for (CountryInstance& other : instance_manager.get_country_instance_manager().get_country_instances()) {
		if (country == other) {
			continue;
		}
		const bool is_over = !country.exists() || !other.exists() || country.is_at_war_with(other);
		if (is_over && country.has_military_access_to(other)) {
			country.set_military_access_to(other, false);
		}
		if (is_over && country.has_alliance_with(other)) {
			country.set_alliance_with(other, false);
		}
		if (country.is_commanding_units(other) && (is_over || !country.is_war_ally_of(other))) {
			country.set_commanding_units(other, false);
		}
		// Great powers can't be in a sphere, and only great powers have one
		if (other.get_sphere_owner_untracked() == &country
			&& (is_over || !country.is_great_power() || other.is_great_power())) {
			other.set_opinion_of(country, OpinionType::Friendly);
		}
	}
}

// Justifying a war

int32_t DiplomacyManager::get_justification_days() const {
	const fixed_point_t speed = defines.get_cb_generation_base_speed();
	return speed > 0
		? std::clamp((fixed_point_t { 100 } / speed).truncate<int32_t>(), 60, 500)
		: DEFAULT_JUSTIFICATION_DAYS;
}

diplomatic_obstacle_t DiplomacyManager::get_justification_obstacle(
	CountryInstance const& country, CountryInstance const& target, const war_demand_t demand, State const* const state
) const {
	using enum diplomatic_obstacle_t;

	switch (instance_manager.get_war_manager().get_war_obstacle(country, target, demand, state)) {
	case war_obstacle_t::NONE:           break;
	case war_obstacle_t::ALREADY_AT_WAR: return AT_WAR;
	case war_obstacle_t::NO_SUCH_COUNTRY: return NO_SUCH_COUNTRY;
	default:                             return INVALID_DEMAND;
	}
	for (WarJustification const& justification : justifications) {
		if (justification.owner.get() == country && justification.target.get() == target) {
			return ALREADY_DONE;
		}
	}
	const fixed_point_t relation_limit = defines.get_make_cb_relation_limit();
	if (relation_limit > 0 && relation_limit < country.get_relations_with(target)) {
		return RELATIONS_TOO_GOOD;
	}
	return country.get_diplomatic_points() < defines.get_make_cb_diplomatic_cost() ? NOT_ENOUGH_POINTS : NONE;
}

bool DiplomacyManager::start_justification(
	CountryInstance& country, CountryInstance& target, const war_demand_t demand, State const* const state
) {
	if (get_justification_obstacle(country, target, demand, state) != diplomatic_obstacle_t::NONE) {
		return false;
	}
	country.change_diplomatic_points(-defines.get_make_cb_diplomatic_cost());
	const Date today = instance_manager.get_today();
	justifications.push_back({
		country, target, demand, demand == war_demand_t::TAKE_STATE ? state : nullptr, today,
		today + get_justification_days()
	});
	return true;
}

bool DiplomacyManager::cancel_justification(CountryInstance& country, CountryInstance& target) {
	return std::erase_if(justifications, [&](WarJustification const& justification) -> bool {
		return justification.owner.get() == country && justification.target.get() == target;
	}) > 0;
}

bool DiplomacyManager::is_justified(
	CountryInstance const& country, CountryInstance const& target, const war_demand_t demand, State const* const state
) const {
	const Date today = instance_manager.get_today();
	return std::any_of(
		justifications.begin(), justifications.end(), [&](WarJustification const& justification) -> bool {
			return justification.owner.get() == country && justification.target.get() == target
				&& justification.demand == demand
				&& (demand != war_demand_t::TAKE_STATE || justification.state == state) && justification.is_ready(today);
		}
	);
}

void DiplomacyManager::tick_justifications() {
	const Date today = instance_manager.get_today();
	std::erase_if(justifications, [this, today](WarJustification const& justification) -> bool {
		return today > justification.ready_date + WarJustification::VALID_DAYS
			|| instance_manager.get_war_manager().get_war_obstacle(
				justification.owner, justification.target, justification.demand, justification.state
			) != war_obstacle_t::NONE;
	});

	// The define is in thousandths per day
	const uint32_t discovery_chance = static_cast<uint32_t>(
		std::clamp(defines.get_cb_detection_chance_base().truncate<int32_t>(), 0, 1000)
	);
	for (WarJustification& justification : justifications) {
		if (justification.is_discovered || justification.is_ready(today)) {
			continue;
		}
		CountryInstance& owner = justification.owner;
		// The same every time the game is played in the same way
		RandomU32 generator {
			(static_cast<uint64_t>(type_safe::get(owner.index)) << 32)
				^ (static_cast<uint64_t>(type_safe::get(justification.target.get().index)) << 48)
				^ static_cast<uint64_t>((today - Date {}).to_int())
		};
		if (generator() % 1000 >= discovery_chance) {
			continue;
		}
		justification.is_discovered = true;
		// The longer it stays a secret, the less it matters
		const int32_t total_days = std::max<int32_t>((justification.ready_date - justification.start_date).to_int(), 1);
		const int32_t remaining_days = (justification.ready_date - today).to_int();
		owner.change_infamy(instance_manager.get_war_manager().get_infamy_cost(
			owner, justification.target, justification.demand, justification.state
		) * remaining_days / total_days);
		justification.target.get().change_relations_with(
			owner, defines.get_on_cb_detected_relation_change().truncate<int32_t>()
		);
	}
}

void DiplomacyManager::tick() {
	const Date today = instance_manager.get_today();
	const bool is_month_start = today.is_month_start();

	for (CountryInstance& country : instance_manager.get_country_instance_manager().get_country_instances()) {
		if (country.is_rebel_country()) {
			continue;
		}
		if (is_month_start && country.exists()) {
			country.change_diplomatic_points(std::max<fixed_point_t>(
				(country_defines.get_base_monthly_diplopoints()
					+ country.get_modifier_effect_value(*modifier_effect_cache.get_diplomatic_points()))
					* (1 + country.get_modifier_effect_value(*modifier_effect_cache.get_diplomatic_points_modifier())),
				0
			));
		}
		if (country.is_great_power()) {
			tick_influence(country);
		}
		// Most countries have no treaties that a war could break, so the others only wait for the next month
		if (is_month_start || country.is_at_war()) {
			end_broken_treaties(country);
		}
		tick_subsidies(country);
	}
	tick_loans();
	tick_justifications();
}
