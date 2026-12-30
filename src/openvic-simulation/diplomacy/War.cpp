#include "War.hpp"

#include <algorithm>
#include <array>
#include <span>

#include "openvic-simulation/country/CountryInstance.hpp"
#include "openvic-simulation/defines/DiplomacyDefines.hpp"
#include "openvic-simulation/defines/MilitaryDefines.hpp"
#include "openvic-simulation/DefinitionManager.hpp"
#include "openvic-simulation/economy/BuildingInstance.hpp"
#include "openvic-simulation/economy/BuildingType.hpp"
#include "openvic-simulation/history/Bookmark.hpp"
#include "openvic-simulation/InstanceManager.hpp"
#include "openvic-simulation/map/ProvinceInstance.hpp"
#include "openvic-simulation/map/State.hpp"
#include "openvic-simulation/military/UnitInstanceGroup.hpp"
#include "openvic-simulation/military/Wargoal.hpp"

using namespace OpenVic;

using enum war_demand_t;
using enum peace_terms_t;

static constexpr int32_t MAX_SCORE = 100;
// How long it takes to occupy a province without forts. The original's formula isn't documented, so this is an estimate.
static constexpr int32_t SIEGE_DAYS = 40;
// Share of the siege which the garrison makes up for each day without besiegers
static constexpr fixed_point_t GARRISON_RECOVERY = fixed_point_t::_0_10;
static const Timespan PEACE_OFFER_DURATION { 30 };
static const Timespan WHITE_PEACE_MIN_DURATION { 365 };
// AI countries give up on wars in which nothing happens
static const Timespan STALEMATE_DURATION { 2 * 365 };
static constexpr int32_t STALEMATE_SCORE = 10;
static constexpr int32_t HOPELESS_SCORE = 50;

static bool contains(std::span<const std::reference_wrapper<CountryInstance>> countries, CountryInstance const& country) {
	return std::any_of(countries.begin(), countries.end(), [&country](CountryInstance const& other) -> bool {
		return other == country;
	});
}

bool War::is_attacker(CountryInstance const& country) const {
	return contains(attackers, country);
}

bool War::is_defender(CountryInstance const& country) const {
	return contains(defenders, country);
}

bool War::is_participant(CountryInstance const& country) const {
	return is_attacker(country) || is_defender(country);
}

bool War::is_leader(CountryInstance const& country) const {
	return attackers.front().get() == country || defenders.front().get() == country;
}

War::participants_t const& War::get_side_of(CountryInstance const& country) const {
	return is_attacker(country) ? attackers : defenders;
}

War::participants_t const& War::get_enemies_of(CountryInstance const& country) const {
	return is_attacker(country) ? defenders : attackers;
}

fixed_point_t War::get_score_for(CountryInstance const& country) const {
	return is_attacker(country) ? score : -score;
}

// Like in the original, forts and ports make a province worth more, and so do cores and above all the capital
static fixed_point_t get_province_value(ProvinceInstance const& province) {
	int32_t value = 1;
	for (BuildingInstance const& building : province.get_buildings()) {
		if (building.building_type.naval_capacity > 0
			|| building.building_type.fort_level > building_level_t(0)) {
			value += static_cast<int32_t>(type_safe::get(building.get_level()));
		}
	}
	CountryInstance const* const owner = province.get_owner();
	if (owner != nullptr) {
		if (province.is_owner_core() && !province.get_is_overseas()) {
			value *= 2;
		}
		if (owner->get_capital() == &province) {
			value *= 3;
		}
	}
	return value;
}

// Percentage of what the owners have that is in the hands of the occupiers
static fixed_point_t get_occupied_percentage(
	std::span<const std::reference_wrapper<CountryInstance>> owners,
	std::span<const std::reference_wrapper<CountryInstance>> occupiers
) {
	fixed_point_t total = 0;
	fixed_point_t occupied = 0;
	for (CountryInstance const& owner : owners) {
		for (ProvinceInstance const* const province : owner.get_owned_provinces()) {
			const fixed_point_t value = get_province_value(*province);
			total += value;
			if (province->is_occupied() && province->get_controller() != nullptr
				&& contains(occupiers, *province->get_controller())) {
				occupied += value;
			}
		}
	}
	return total > 0 ? occupied * MAX_SCORE / total : fixed_point_t::_0;
}

WarManager::WarManager(InstanceManager& new_instance_manager, DefinitionManager const& definition_manager)
	: instance_manager { new_instance_manager },
	diplomacy_defines { definition_manager.get_define_manager().get_diplomacy_defines() },
	military_defines { definition_manager.get_define_manager().get_military_defines() } {}

War* WarManager::find_war(unique_id_t war_id) {
	const auto it = std::find_if(wars.begin(), wars.end(), [war_id](War const& war) -> bool {
		return war.id == war_id;
	});
	return it != wars.end() ? &*it : nullptr;
}

War const* WarManager::get_war(unique_id_t war_id) const {
	return const_cast<WarManager*>(this)->find_war(war_id);
}

std::optional<Date> WarManager::get_truce_end(CountryInstance const& first, CountryInstance const& second) const {
	const Date today = instance_manager.get_today();
	for (truce_t const& truce : truces) {
		if (truce.end_date > today && ((truce.first == &first && truce.second == &second)
			|| (truce.first == &second && truce.second == &first))) {
			return truce.end_date;
		}
	}
	return std::nullopt;
}

bool WarManager::are_overlord_and_subject(CountryInstance const& first, CountryInstance const& second) const {
	return std::any_of(subjects.begin(), subjects.end(), [&](subject_t const& subject) -> bool {
		return (subject.overlord == &first && subject.subject == &second)
			|| (subject.overlord == &second && subject.subject == &first);
	});
}

bool WarManager::are_enemies_of_friends(CountryInstance const& first, CountryInstance const& second) const {
	const auto is_friend_at_war = [this](CountryInstance const& country, CountryInstance const& other) -> bool {
		return std::any_of(
			other.get_war_enemies().begin(), other.get_war_enemies().end(), [&](CountryInstance const& enemy) -> bool {
				return country.has_alliance_with(enemy) || country.is_war_ally_of(enemy)
					|| are_overlord_and_subject(country, enemy);
			}
		);
	};
	return is_friend_at_war(first, second) || is_friend_at_war(second, first);
}

bool WarManager::can_call_ally(CountryInstance const& country, CountryInstance const& ally) const {
	return std::any_of(wars.begin(), wars.end(), [&](War const& war) -> bool {
		if (!war.is_participant(country) || war.is_participant(ally)) {
			return false;
		}
		War::participants_t const& enemies = war.get_enemies_of(country);
		return std::none_of(enemies.begin(), enemies.end(), [&](CountryInstance const& enemy) -> bool {
			return ally.has_alliance_with(enemy) || ally.is_war_ally_of(enemy) || are_overlord_and_subject(ally, enemy);
		});
	});
}

void WarManager::call_ally(CountryInstance& country, CountryInstance& ally) {
	for (War& war : wars) {
		if (war.is_participant(country)) {
			join_war(war, ally, war.is_attacker(country), false);
		}
	}
	update_relationships();
	update_scores();
}

void WarManager::apply_history() {
	CountryInstanceManager& countries = instance_manager.get_country_instance_manager();
	DiplomaticHistoryManager const& history =
		instance_manager.definition_manager.get_history_manager().get_diplomacy_manager();
	const Date today = instance_manager.get_today();

	for (AllianceHistory const& alliance : history.get_alliances(today)) {
		countries.get_country_instance_by_definition(alliance.first).set_alliance_with(
			countries.get_country_instance_by_definition(alliance.second), true
		);
	}
	for (SubjectHistory const& subject : history.get_subjects(today)) {
		subjects.push_back({
			&countries.get_country_instance_by_definition(subject.overlord),
			&countries.get_country_instance_by_definition(subject.subject)
		});
	}

	for (WarHistory const& war_history : history.get_wars(today)) {
		War war { last_war_id + 1, today };
		const auto add_participants = [&](
			std::span<const WarHistory::war_participant_t> participants, War::participants_t& side
		) -> void {
			for (WarHistory::war_participant_t const& participant : participants) {
				CountryInstance& country = countries.get_country_instance_by_definition(participant.country);
				if (participant.get_period().is_date_in_period(today) && country.exists() && !war.is_participant(country)) {
					side.emplace_back(country);
				}
			}
		};
		add_participants(war_history.get_attackers(), war.attackers);
		add_participants(war_history.get_defenders(), war.defenders);
		if (war.attackers.empty() || war.defenders.empty()) {
			continue;
		}

		for (WarHistory::added_wargoal_t const& wargoal : war_history.get_wargoals()) {
			CountryInstance& actor = countries.get_country_instance_by_definition(wargoal.actor);
			CountryInstance& receiver = countries.get_country_instance_by_definition(wargoal.receiver);
			if (wargoal.date_added > today || !war.is_participant(actor) || !war.is_participant(receiver)) {
				continue;
			}
			using enum WargoalType::peace_options_t;
			const WargoalType::peace_options_t options = wargoal.wargoal.get_peace_options();
			war_demand_t demand = STATUS_QUO;
			State const* state = nullptr;
			if ((options & PO_ANNEX) == PO_ANNEX) {
				demand = ANNEX;
			} else if ((options & PO_DEMAND_STATE) == PO_DEMAND_STATE && wargoal.target.has_value()) {
				demand = TAKE_STATE;
				state = instance_manager.get_map_instance().get_province_instance_by_definition(
					**wargoal.target
				).get_state();
			} else if ((options & PO_REMOVE_PRESTIGE) == PO_REMOVE_PRESTIGE) {
				demand = HUMILIATE;
			}
			if (get_demand_obstacle(actor, receiver, demand, state) != war_obstacle_t::NONE) {
				demand = STATUS_QUO;
				state = nullptr;
			}
			war.goals.push_back({ actor, receiver, demand, state });
		}
		wars.push_back(std::move(war));
		++last_war_id;
	}

	update_relationships();
	update_scores();
}

war_obstacle_t WarManager::get_demand_obstacle(
	CountryInstance const& country, CountryInstance const& target, war_demand_t demand, State const* state
) const {
	using enum war_obstacle_t;

	const size_t target_state_count = target.get_states().size();
	switch (demand) {
	case HUMILIATE:
		return NONE;
	case TAKE_STATE:
		// The last state can only be taken by annexing the country, and the capital only together with everything else
		return state != nullptr && state->get_owner() == &target && target_state_count > 1
			&& (target.get_capital() == nullptr || target.get_capital()->get_state() != state) ? NONE : INVALID_DEMAND;
	case ANNEX:
		return target_state_count == 1 ? NONE : INVALID_DEMAND;
	default:
		return INVALID_DEMAND;
	}
}

bool WarManager::is_in_reach(
	CountryInstance const& country, CountryInstance const& target, war_demand_t demand, State const* state
) const {
	const auto is_coastal = [](ProvinceInstance const* province) -> bool {
		return province->province_definition.is_coastal();
	};
	const bool has_coast =
		std::any_of(country.get_owned_provinces().begin(), country.get_owned_provinces().end(), is_coastal);

	const auto is_province_in_reach = [this, &country, has_coast](ProvinceInstance const& province) -> bool {
		if (has_coast && province.province_definition.is_coastal()) {
			return true;
		}
		return std::any_of(
			province.province_definition.get_adjacencies().begin(), province.province_definition.get_adjacencies().end(),
			[this, &country](ProvinceDefinition::adjacency_t const& adjacency) -> bool {
				return instance_manager.get_map_instance().get_province_instance_by_definition(
					adjacency.get_to()
				).get_owner() == &country;
			}
		);
	};

	switch (demand) {
	case TAKE_STATE:
		return state != nullptr
			&& std::any_of(state->get_provinces().begin(), state->get_provinces().end(), is_province_in_reach);
	case ANNEX:
		return std::any_of(
			target.get_owned_provinces().begin(), target.get_owned_provinces().end(),
			[&is_province_in_reach](ProvinceInstance const* province) -> bool { return is_province_in_reach(*province); }
		);
	default:
		return true;
	}
}

war_obstacle_t WarManager::get_goal_obstacle(
	CountryInstance const& country, CountryInstance const& target, war_demand_t demand, State const* state
) const {
	const war_obstacle_t obstacle = get_demand_obstacle(country, target, demand, state);
	if (obstacle != war_obstacle_t::NONE) {
		return obstacle;
	}
	return is_in_reach(country, target, demand, state) ? war_obstacle_t::NONE : war_obstacle_t::OUT_OF_REACH;
}

war_obstacle_t WarManager::get_war_obstacle(
	CountryInstance const& country, CountryInstance const& target, war_demand_t demand, State const* state
) const {
	using enum war_obstacle_t;

	if (country == target || !country.exists() || !target.exists()) {
		return NO_SUCH_COUNTRY;
	}
	if (country.is_at_war_with(target)) {
		return ALREADY_AT_WAR;
	}
	// Friends in another war can't become enemies before it is over
	if (country.has_alliance_with(target) || country.is_war_ally_of(target)) {
		return ALLIED;
	}
	if (are_overlord_and_subject(country, target)) {
		return OVERLORD_OR_SUBJECT;
	}
	return get_goal_obstacle(country, target, demand, state);
}

fixed_point_t WarManager::get_peace_cost(war_demand_t demand) const {
	switch (demand) {
	case HUMILIATE:
		return diplomacy_defines.get_peace_cost_prestige();
	case TAKE_STATE:
		return diplomacy_defines.get_peace_cost_demand_state();
	case ANNEX:
		return diplomacy_defines.get_peace_cost_annex();
	default:
		return diplomacy_defines.get_peace_cost_status_quo();
	}
}

fixed_point_t WarManager::get_infamy_cost(
	CountryInstance const& country, CountryInstance const& target, war_demand_t demand, State const* state
) const {
	const bool breaks_truce = !country.is_at_war_with(target) && get_truce_end(country, target).has_value();
	// Nobody minds a country which takes back what belongs to it
	const auto is_core = [&country](ProvinceInstance const& province) -> bool {
		return std::any_of(
			province.get_cores().begin(), province.get_cores().end(),
			[&country](CountryInstance const* core) -> bool { return core == &country; }
		);
	};
	const bool is_justified = instance_manager.get_diplomacy_manager().is_justified(country, target, demand, state);
	switch (demand) {
	case HUMILIATE:
		return (is_justified ? fixed_point_t::_0 : diplomacy_defines.get_infamy_prestige())
			+ (breaks_truce ? diplomacy_defines.get_breaktruce_infamy_prestige() : fixed_point_t::_0);
	case TAKE_STATE: {
		const bool is_own = state != nullptr
			&& std::all_of(state->get_provinces().begin(), state->get_provinces().end(), is_core);
		return (is_own || is_justified ? fixed_point_t::_0 : diplomacy_defines.get_infamy_demand_state())
			+ (breaks_truce ? diplomacy_defines.get_breaktruce_infamy_demand_state() : fixed_point_t::_0);
	}
	case ANNEX: {
		const bool is_own = std::all_of(
			target.get_owned_provinces().begin(), target.get_owned_provinces().end(),
			[&is_core](ProvinceInstance const* province) -> bool { return is_core(*province); }
		);
		return (is_own || is_justified ? fixed_point_t::_0 : diplomacy_defines.get_infamy_annex())
			+ (breaks_truce ? diplomacy_defines.get_breaktruce_infamy_annex() : fixed_point_t::_0);
	}
	default:
		return 0;
	}
}

void WarManager::add_goal(War& war, WarGoal const& goal) {
	CountryInstance& owner = goal.owner;
	owner.change_infamy(get_infamy_cost(owner, goal.target, goal.demand, goal.state));
	war.goals.push_back(goal);
}

void WarManager::join_war(War& war, CountryInstance& country, bool as_attacker, bool call_friends) {
	if (!country.exists() || war.is_participant(country)) {
		return;
	}
	War::participants_t& side = as_attacker ? war.attackers : war.defenders;
	War::participants_t const& enemies = as_attacker ? war.defenders : war.attackers;
	// Nobody fights their friends for somebody else
	if (!side.empty()) {
		for (CountryInstance const& enemy : enemies) {
			if (country.has_alliance_with(enemy) || country.is_war_ally_of(enemy)
				|| are_overlord_and_subject(country, enemy)) {
				return;
			}
		}
	}
	side.emplace_back(country);

	for (subject_t const& subject : subjects) {
		if (subject.overlord == &country) {
			join_war(war, *subject.subject, as_attacker, false);
		} else if (subject.subject == &country) {
			join_war(war, *subject.overlord, as_attacker, false);
		}
	}
	if (call_friends) {
		for (CountryInstance& other : instance_manager.get_country_instance_manager().get_country_instances()) {
			// Players aren't pulled into wars of others
			if (other.is_ai() && other.has_alliance_with(country)) {
				join_war(war, other, as_attacker, false);
			}
		}
	}
}

bool WarManager::declare_war(CountryInstance& country, CountryInstance& target, war_demand_t demand, State const* state) {
	if (get_war_obstacle(country, target, demand, state) != war_obstacle_t::NONE) {
		return false;
	}

	War war { ++last_war_id, instance_manager.get_today() };
	// Both leaders first, so that friends of both see each other
	war.attackers.emplace_back(country);
	join_war(war, target, false, true);
	for (subject_t const& subject : subjects) {
		if (subject.overlord == &country) {
			join_war(war, *subject.subject, true, false);
		}
	}
	for (CountryInstance& other : instance_manager.get_country_instance_manager().get_country_instances()) {
		if (other.is_ai() && other.has_alliance_with(country)) {
			join_war(war, other, true, false);
		}
	}

	if (get_truce_end(country, target).has_value()) {
		country.change_prestige(
			demand == HUMILIATE ? diplomacy_defines.get_breaktruce_prestige_prestige()
				: demand == TAKE_STATE ? diplomacy_defines.get_breaktruce_prestige_demand_state()
				: diplomacy_defines.get_breaktruce_prestige_annex()
		);
	}
	add_goal(war, { country, target, demand, demand == TAKE_STATE ? state : nullptr });
	const auto relation_change = static_cast<CountryRelationManager::relation_value_type>(
		diplomacy_defines.get_declarewar_relation_on_accept().truncate<int32_t>()
	);
	target.change_relations_with(country, relation_change);
	country.change_relations_with(target, relation_change);

	wars.push_back(std::move(war));
	update_relationships();
	update_scores();
	return true;
}

bool WarManager::add_war_goal(
	unique_id_t war_id, CountryInstance& country, CountryInstance& target, war_demand_t demand, State const* state
) {
	War* const war = find_war(war_id);
	if (war == nullptr || !war->is_leader(country) || !contains(war->get_enemies_of(country), target)
		|| get_goal_obstacle(country, target, demand, state) != war_obstacle_t::NONE) {
		return false;
	}
	const State* const goal_state = demand == TAKE_STATE ? state : nullptr;
	for (WarGoal const& goal : war->goals) {
		// Nobody can win the same thing twice
		if (goal.target.get() == target && goal.demand == demand && goal.state == goal_state) {
			return false;
		}
	}
	add_goal(*war, { country, target, demand, goal_state });
	return true;
}

void WarManager::update_relationships() {
	const std::span<CountryInstance> countries = instance_manager.get_country_instance_manager().get_country_instances();
	for (CountryInstance& country : countries) {
		country.clear_wars();
	}
	for (War const& war : wars) {
		for (CountryInstance& attacker : war.attackers) {
			for (CountryInstance& defender : war.defenders) {
				if (!attacker.is_at_war_with(defender)) {
					attacker.set_at_war_with(defender, true);
				}
			}
		}
		for (War::participants_t const* side : { &war.attackers, &war.defenders }) {
			for (CountryInstance& first : *side) {
				for (CountryInstance const& second : *side) {
					if (first != second) {
						first.add_war_ally(second);
					}
				}
			}
		}
	}
}

void WarManager::update_score(War& war) {
	war.score = std::clamp<fixed_point_t>(
		get_occupied_percentage(war.defenders, war.attackers) - get_occupied_percentage(war.attackers, war.defenders)
			+ war.battle_score,
		-MAX_SCORE, MAX_SCORE
	);
}

void WarManager::update_scores() {
	for (War& war : wars) {
		update_score(war);
	}
}

void WarManager::add_battle_score(
	CountryInstance const& winner, CountryInstance const& loser, const fixed_point_t points
) {
	const fixed_point_t max_score = diplomacy_defines.get_max_warscore_from_battles();
	for (War& war : wars) {
		if (war.is_participant(winner) && contains(war.get_enemies_of(winner), loser)) {
			war.battle_score = std::clamp(
				war.battle_score + (war.is_attacker(winner) ? points : -points), -max_score, max_score
			);
		}
	}
}

void WarManager::tick() {
	if (wars.empty() && besieged_provinces.empty() && truces.empty()) {
		return;
	}
	const Date today = instance_manager.get_today();

	tick_sieges();
	update_scores();

	std::erase_if(peace_offers, [today](PeaceOffer const& offer) -> bool {
		return offer.expiry_date <= today;
	});
	std::erase_if(truces, [today](truce_t const& truce) -> bool {
		return truce.end_date <= today;
	});

	if (today.is_month_start()) {
		// Peace removes wars
		memory::vector<unique_id_t> war_ids;
		for (War const& war : wars) {
			war_ids.push_back(war.id);
		}
		for (const unique_id_t war_id : war_ids) {
			if (War* const war = find_war(war_id); war != nullptr) {
				tick_ai(*war);
			}
		}
	}
}

void WarManager::tick_sieges() {
	struct siege_t {
		std::reference_wrapper<ProvinceInstance> province;
		std::reference_wrapper<CountryInstance> besieger;
		size_t brigades;
	};
	memory::vector<siege_t> sieges;

	for (CountryInstance& country : instance_manager.get_country_instance_manager().get_country_instances()) {
		if (!country.is_at_war()) {
			continue;
		}
		for (ArmyInstance& army : country.get_armies()) {
			ProvinceInstance& province = instance_manager.get_map_instance().get_province_instance_by_definition(
				army.get_location().province_definition
			);
			if (army.empty() || army.is_moving() || army.get_transport_navy() != nullptr
				|| province.get_controller() == nullptr || !country.is_at_war_with(*province.get_controller())) {
				continue;
			}
			const auto it = std::find_if(sieges.begin(), sieges.end(), [&province](siege_t const& siege) -> bool {
				return &siege.province.get() == &province;
			});
			if (it != sieges.end()) {
				it->brigades += army.get_unit_count();
			} else {
				sieges.push_back({ province, country, army.get_unit_count() });
			}
		}
	}

	// Garrisons recover once nobody besieges them any more
	std::erase_if(besieged_provinces, [&sieges](ProvinceInstance& province) -> bool {
		if (std::any_of(sieges.begin(), sieges.end(), [&province](siege_t const& siege) -> bool {
			return &siege.province.get() == &province;
		})) {
			return false;
		}
		province.set_siege_progress(std::max(fixed_point_t::_0, province.get_siege_progress() - GARRISON_RECOVERY));
		return province.get_siege_progress() <= 0;
	});

	for (siege_t const& siege : sieges) {
		ProvinceInstance& province = siege.province;
		CountryInstance& besieger = siege.besieger;

		// Nobody can besiege a province while enemies stand in the way
		const bool is_contested = std::any_of(
			province.get_armies().begin(), province.get_armies().end(), [&besieger](ArmyInstance const& army) -> bool {
				return !army.empty() && besieger.is_at_war_with(army.get_country());
			}
		);
		if (is_contested) {
			continue;
		}

		int32_t fort_level = 0;
		for (BuildingInstance const& building : province.get_buildings()) {
			fort_level += static_cast<int32_t>(
				type_safe::get(building.get_level()) * type_safe::get(building.building_type.fort_level)
			);
		}
		const int32_t min_brigades = std::max<int32_t>(military_defines.get_siege_brigades_min(), 1);
		const int32_t max_brigades = std::max<int32_t>(military_defines.get_siege_brigades_max(), min_brigades);
		const int32_t brigades = static_cast<int32_t>(siege.brigades);
		const fixed_point_t brigade_factor = brigades < min_brigades
			? fixed_point_t { brigades } / min_brigades
			: fixed_point_t::_1
				+ military_defines.get_siege_brigades_bonus() * (std::min(brigades, max_brigades) - min_brigades);

		if (province.get_siege_progress() <= 0) {
			besieged_provinces.emplace_back(province);
		}
		province.set_siege_progress(province.get_siege_progress() + brigade_factor / (SIEGE_DAYS * (1 + fort_level)));
		if (province.get_siege_progress() < fixed_point_t::_1) {
			continue;
		}

		// Land of the own side is given back to its owner
		CountryInstance* const owner = province.get_owner();
		const bool is_liberated = owner != nullptr && (*owner == besieger || besieger.is_war_ally_of(*owner))
			&& !besieger.is_at_war_with(*owner);
		province.set_controller(is_liberated ? owner : &besieger);
		province.set_siege_progress(0);
		std::erase_if(besieged_provinces, [&province](ProvinceInstance const& other) -> bool {
			return &other == &province;
		});
	}
}

fixed_point_t WarManager::get_peace_score(
	War const& war, CountryInstance const& sender, CountryInstance const& receiver
) const {
	if (war.is_leader(sender) && war.is_leader(receiver)) {
		return war.get_score_for(sender);
	}
	// Whoever leaves a war early only cares about their own country
	const auto get_loss = [&war](CountryInstance const& country) -> fixed_point_t {
		const std::array<std::reference_wrapper<CountryInstance>, 1> owners { const_cast<CountryInstance&>(country) };
		return get_occupied_percentage(owners, war.get_enemies_of(country));
	};
	fixed_point_t score = get_loss(receiver) - get_loss(sender);
	if (war.is_leader(sender) || war.is_leader(receiver)) {
		score += war.is_attacker(sender) ? war.battle_score : -war.battle_score;
	}
	return std::clamp<fixed_point_t>(score, -MAX_SCORE, MAX_SCORE);
}

// Whether the goal is part of a peace in which the winner's side gets what it wants from the loser
static bool is_goal_included(War const& war, WarGoal const& goal, CountryInstance const& winner, CountryInstance const& loser) {
	if (!contains(war.get_side_of(winner), goal.owner)) {
		return false;
	}
	const bool ends_war = war.is_leader(winner) && war.is_leader(loser);
	// A country which leaves early only settles its own business
	return ends_war || (war.is_leader(loser) ? goal.owner.get() == winner : goal.target.get() == loser);
}

fixed_point_t WarManager::get_peace_cost(
	War const& war, CountryInstance const& sender, CountryInstance const& receiver, peace_terms_t terms
) const {
	fixed_point_t cost = 0;
	if (terms == DEMAND) {
		for (WarGoal const& goal : war.goals) {
			if (is_goal_included(war, goal, sender, receiver)) {
				cost += get_peace_cost(goal.demand);
			}
		}
	}
	return std::min<fixed_point_t>(cost, MAX_SCORE);
}

bool WarManager::can_offer_peace(
	War const& war, CountryInstance const& sender, CountryInstance const& receiver, peace_terms_t terms
) const {
	if (!war.is_participant(sender) || !contains(war.get_enemies_of(sender), receiver)
		|| (!war.is_leader(sender) && !war.is_leader(receiver))) {
		return false;
	}
	if (terms == WHITE_PEACE) {
		return true;
	}
	CountryInstance const& winner = terms == DEMAND ? sender : receiver;
	CountryInstance const& loser = terms == DEMAND ? receiver : sender;
	return std::any_of(war.goals.begin(), war.goals.end(), [&](WarGoal const& goal) -> bool {
		return goal.demand != STATUS_QUO && is_goal_included(war, goal, winner, loser);
	});
}

bool WarManager::would_ai_accept_peace(
	War const& war, CountryInstance const& sender, CountryInstance const& receiver, peace_terms_t terms
) const {
	const fixed_point_t score = get_peace_score(war, sender, receiver);
	switch (terms) {
	case CONCEDE:
		return true;
	case WHITE_PEACE:
		// Good for whoever is losing, and for everyone once nobody gets anywhere
		return score > STALEMATE_SCORE || (score > -STALEMATE_SCORE
			&& instance_manager.get_today() - war.start_date >= WHITE_PEACE_MIN_DURATION);
	default:
		return score > 0 && score >= get_peace_cost(war, sender, receiver, DEMAND);
	}
}

bool WarManager::offer_peace(
	unique_id_t war_id, CountryInstance& sender, CountryInstance& receiver, peace_terms_t terms
) {
	War* const war = find_war(war_id);
	if (war == nullptr || !can_offer_peace(*war, sender, receiver, terms)) {
		return false;
	}

	const bool has_receiver_lost = terms == DEMAND && get_peace_score(*war, sender, receiver) >= MAX_SCORE;
	if (has_receiver_lost || (receiver.is_ai() && would_ai_accept_peace(*war, sender, receiver, terms))) {
		make_peace(*war, sender, receiver, terms);
		return true;
	}
	if (receiver.is_ai()) {
		return false;
	}

	std::erase_if(peace_offers, [&](PeaceOffer const& offer) -> bool {
		return offer.war_id == war_id && offer.sender.get() == sender && offer.receiver.get() == receiver;
	});
	peace_offers.push_back({
		war_id, sender, receiver, terms, instance_manager.get_today() + PEACE_OFFER_DURATION
	});
	return true;
}

bool WarManager::answer_peace_offer(
	unique_id_t war_id, CountryInstance& sender, CountryInstance& receiver, bool accept
) {
	const auto it = std::find_if(peace_offers.begin(), peace_offers.end(), [&](PeaceOffer const& offer) -> bool {
		return offer.war_id == war_id && offer.sender.get() == sender && offer.receiver.get() == receiver;
	});
	if (it == peace_offers.end()) {
		return false;
	}
	const peace_terms_t terms = it->terms;
	peace_offers.erase(it);

	War* const war = find_war(war_id);
	if (accept && war != nullptr && can_offer_peace(*war, sender, receiver, terms)) {
		make_peace(*war, sender, receiver, terms);
	}
	return true;
}

void WarManager::tick_ai(War& war) {
	const bool is_stalemate = instance_manager.get_today() - war.start_date >= STALEMATE_DURATION;
	CountryInstance& attacker = war.attackers.front();
	CountryInstance& defender = war.defenders.front();
	const unique_id_t war_id = war.id;

	for (auto const& [sender, receiver] : {
		std::pair<CountryInstance&, CountryInstance&> { attacker, defender },
		std::pair<CountryInstance&, CountryInstance&> { defender, attacker }
	}) {
		if (!sender.is_ai()) {
			continue;
		}
		const fixed_point_t score = war.get_score_for(sender);
		peace_terms_t terms;
		if (score > 0 && score >= get_peace_cost(war, sender, receiver, DEMAND)
			&& can_offer_peace(war, sender, receiver, DEMAND)) {
			terms = DEMAND;
		} else if (score <= -HOPELESS_SCORE) {
			terms = can_offer_peace(war, sender, receiver, CONCEDE) ? CONCEDE : WHITE_PEACE;
		} else if (is_stalemate && score < STALEMATE_SCORE) {
			terms = WHITE_PEACE;
		} else {
			continue;
		}
		offer_peace(war_id, sender, receiver, terms);
		if (find_war(war_id) == nullptr) {
			return;
		}
	}
}

void WarManager::annex(CountryInstance& winner, CountryInstance& loser) {
	// Changing the owner changes the list
	const memory::vector<ProvinceInstance*> provinces {
		loser.get_owned_provinces().begin(), loser.get_owned_provinces().end()
	};
	for (ProvinceInstance* const province : provinces) {
		province->set_owner(&winner);
		province->set_controller(&winner);
	}
	const memory::vector<ProvinceInstance*> occupied_provinces {
		loser.get_controlled_provinces().begin(), loser.get_controlled_provinces().end()
	};
	for (ProvinceInstance* const province : occupied_provinces) {
		province->set_controller(province->get_owner());
	}
	instance_manager.get_unit_instance_manager().disband_all(loser);
}

void WarManager::carry_out(War const& war, WarGoal const& goal) {
	CountryInstance& winner = goal.owner;
	CountryInstance& loser = goal.target;
	// Something else may have changed the state or country since the demand was made
	if (goal.demand == STATUS_QUO || get_demand_obstacle(winner, loser, goal.demand, goal.state) != war_obstacle_t::NONE) {
		return;
	}

	const fixed_point_t prestige = std::max(fixed_point_t::_0, winner.get_prestige_untracked());
	switch (goal.demand) {
	case HUMILIATE:
		winner.change_prestige(
			diplomacy_defines.get_prestige_prestige_base() + diplomacy_defines.get_prestige_prestige() * prestige
		);
		loser.change_prestige(-(
			diplomacy_defines.get_prestige_reduction_base()
			+ diplomacy_defines.get_prestige_reduction() * std::max(fixed_point_t::_0, loser.get_prestige_untracked())
		));
		break;
	case TAKE_STATE:
		winner.change_prestige(
			diplomacy_defines.get_prestige_demand_state_base() + diplomacy_defines.get_prestige_demand_state() * prestige
		);
		for (ProvinceInstance& province : goal.state->get_provinces()) {
			province.set_owner(&winner);
			province.set_controller(&winner);
		}
		break;
	case ANNEX:
		winner.change_prestige(
			diplomacy_defines.get_prestige_annex_base() + diplomacy_defines.get_prestige_annex() * prestige
		);
		annex(winner, loser);
		break;
	default:
		break;
	}
}

void WarManager::make_peace(War& war, CountryInstance& sender, CountryInstance& receiver, peace_terms_t terms) {
	const Date today = instance_manager.get_today();
	const unique_id_t war_id = war.id;
	const bool ends_war = war.is_leader(sender) && war.is_leader(receiver);

	if (terms != WHITE_PEACE) {
		CountryInstance& winner = terms == DEMAND ? sender : receiver;
		CountryInstance& loser = terms == DEMAND ? receiver : sender;
		for (WarGoal const& goal : war.goals) {
			if (is_goal_included(war, goal, winner, loser)) {
				carry_out(war, goal);
			}
		}
		loser.set_last_war_loss_date(today);
	}

	// Truces between those who stop fighting each other
	const Date truce_end = today + diplomacy_defines.get_base_truce_duration();
	CountryInstance& leaving = war.is_leader(receiver) ? sender : receiver;
	for (CountryInstance& attacker : war.attackers) {
		for (CountryInstance& defender : war.defenders) {
			if (ends_war || attacker == leaving || defender == leaving) {
				truces.push_back({ &attacker, &defender, truce_end });
			}
		}
	}

	if (ends_war) {
		std::erase_if(wars, [war_id](War const& other) -> bool { return other.id == war_id; });
	} else {
		std::erase_if(war.goals, [&leaving](WarGoal const& goal) -> bool {
			return goal.owner.get() == leaving || goal.target.get() == leaving;
		});
		for (War::participants_t* side : { &war.attackers, &war.defenders }) {
			std::erase_if(*side, [&leaving](CountryInstance const& country) -> bool { return country == leaving; });
		}
	}

	// Countries which were annexed leave all of their wars
	for (War& other : wars) {
		std::erase_if(other.goals, [](WarGoal const& goal) -> bool {
			return !goal.owner.get().exists() || !goal.target.get().exists();
		});
		for (War::participants_t* side : { &other.attackers, &other.defenders }) {
			std::erase_if(*side, [](CountryInstance const& country) -> bool { return !country.exists(); });
		}
	}
	std::erase_if(wars, [](War const& other) -> bool {
		return other.attackers.empty() || other.defenders.empty();
	});
	std::erase_if(peace_offers, [this](PeaceOffer const& offer) -> bool {
		War const* const offer_war = get_war(offer.war_id);
		return offer_war == nullptr || !can_offer_peace(*offer_war, offer.sender, offer.receiver, offer.terms);
	});

	update_relationships();

	// Everyone gives back what they occupied from countries they no longer fight
	for (ProvinceInstance& province : instance_manager.get_map_instance().get_province_instances()) {
		CountryInstance* const owner = province.get_owner();
		CountryInstance* const controller = province.get_controller();
		if (owner != nullptr && controller != nullptr && owner != controller && !controller->is_rebel_country()
			&& !owner->is_at_war_with(*controller)) {
			province.set_controller(owner);
		}
	}
	update_scores();
}
