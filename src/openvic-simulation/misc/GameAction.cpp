#include "GameAction.hpp"

#include <algorithm>

#include "openvic-simulation/core/Typedefs.hpp"
#include "openvic-simulation/DefinitionManager.hpp"
#include "openvic-simulation/InstanceManager.hpp"
#include "openvic-simulation/map/ProvinceInstance.hpp"
#include "openvic-simulation/map/State.hpp"

using namespace OpenVic;

bool GameActionManager::VariantVisitor::operator() (none_argument_t const& argument) const {
	return false;
}

// Core
bool GameActionManager::VariantVisitor::operator() (tick_argument_t const& argument) const {
	instance_manager.tick();
	return true;
}

bool GameActionManager::VariantVisitor::operator() (set_pause_argument_t const& new_is_paused) const {
	const bool old_pause = instance_manager.get_simulation_clock().is_paused();
	instance_manager.get_simulation_clock().set_paused(type_safe::get(new_is_paused));
	return old_pause != instance_manager.get_simulation_clock().is_paused();
}

bool GameActionManager::VariantVisitor::operator() (set_speed_argument_t const& new_speed) const {
	const SimulationClock::speed_t old_speed = instance_manager.get_simulation_clock().get_simulation_speed();
	instance_manager.get_simulation_clock().set_simulation_speed(type_safe::get(new_speed));
	return old_speed != instance_manager.get_simulation_clock().get_simulation_speed();
}

bool GameActionManager::VariantVisitor::operator() (set_ai_argument_t const& argument) const {
	const auto [country_index, new_is_ai] = argument;
	CountryInstance& country = instance_manager.get_country_instance_manager().get_country_instance_by_index(country_index);

	const bool old_ai = country.is_ai();
	country.set_ai(new_is_ai);
	return old_ai != country.is_ai();
}

bool GameActionManager::VariantVisitor::operator() (set_ai_goal_argument_t const& argument) const {
	const auto [country_index, new_goal] = argument;
	CountryInstance& country = instance_manager.get_country_instance_manager().get_country_instance_by_index(country_index);

	CountryAIState& ai_state = country.get_ai_state();
	const ai_goal_t old_goal = ai_state.goal;
	ai_state.set_goal(new_goal, instance_manager.get_today());
	return old_goal != ai_state.goal;
}

// Diplomacy
bool GameActionManager::VariantVisitor::operator() (change_relation_argument_t const& argument) const {
	const auto [country_index, target_index, change] = argument;
	if (country_index == target_index) {
		spdlog::error_s("Attempted to change a country's relation with itself!");
		return false;
	}
	CountryInstanceManager& country_instance_manager = instance_manager.get_country_instance_manager();
	return country_instance_manager.get_country_instance_by_index(country_index).change_relations_with(
		country_instance_manager.get_country_instance_by_index(target_index), change
	);
}

// Production
bool GameActionManager::VariantVisitor::operator() (expand_province_building_argument_t const& argument) const {
	const auto [country_index, province_index, province_building_index] = argument;
	CountryInstance& country = instance_manager.get_country_instance_manager().get_country_instance_by_index(country_index);
	
	ProvinceInstance* province = instance_manager.get_map_instance().get_province_instance_by_index(province_index);

	if (OV_unlikely(province == nullptr)) {
		spdlog::error_s("GAME_ACTION_EXPAND_PROVINCE_BUILDING called with invalid province index: {}", province_index);
		return false;
	}

	return province->expand_building(
		instance_manager.definition_manager.get_modifier_manager().get_modifier_effect_cache(),
		province_building_index,
		country
	);
}

// Factories, any province of the state can be given
static State* get_state_of_province(InstanceManager& instance_manager, const province_index_t province_index) {
	ProvinceInstance* const province = instance_manager.get_map_instance().get_province_instance_by_index(province_index);
	return province != nullptr ? province->get_state() : nullptr;
}

template<typename Callback>
static bool execute_factory_action(
	InstanceManager& instance_manager,
	const country_index_t country_index,
	const province_index_t province_index,
	const building_type_index_t building_type_index,
	Callback&& callback
) {
	State* const state = get_state_of_province(instance_manager, province_index);
	BuildingType const* const building_type = instance_manager.definition_manager.get_economy_manager()
		.get_building_type_manager().get_building_type_by_index(building_type_index);
	if (OV_unlikely(state == nullptr || building_type == nullptr)) {
		spdlog::error_s("Factory action with invalid province {} or building type {}", province_index, building_type_index);
		return false;
	}
	return callback(
		*state, *building_type, instance_manager.get_country_instance_manager().get_country_instance_by_index(country_index)
	);
}

bool GameActionManager::VariantVisitor::operator() (build_factory_argument_t const& argument) const {
	const auto [country_index, province_index, building_type_index] = argument;
	return execute_factory_action(
		instance_manager, country_index, province_index, building_type_index,
		[this](State& state, BuildingType const& building_type, CountryInstance& country) -> bool {
			return state.build_factory(
				building_type, country, instance_manager.get_market_instance(), instance_manager.get_today()
			);
		}
	);
}

bool GameActionManager::VariantVisitor::operator() (expand_factory_argument_t const& argument) const {
	const auto [country_index, province_index, building_type_index] = argument;
	return execute_factory_action(
		instance_manager, country_index, province_index, building_type_index,
		[](State& state, BuildingType const& building_type, CountryInstance& country) -> bool {
			return state.expand_factory(building_type, country);
		}
	);
}

bool GameActionManager::VariantVisitor::operator() (destroy_factory_argument_t const& argument) const {
	const auto [country_index, province_index, building_type_index] = argument;
	return execute_factory_action(
		instance_manager, country_index, province_index, building_type_index,
		[](State& state, BuildingType const& building_type, CountryInstance& country) -> bool {
			return state.destroy_factory(building_type, country);
		}
	);
}

bool GameActionManager::VariantVisitor::operator() (set_factory_closed_argument_t const& argument) const {
	const auto [country_index, province_index, building_type_index, closed] = argument;
	return execute_factory_action(
		instance_manager, country_index, province_index, building_type_index,
		[closed = closed](State& state, BuildingType const& building_type, CountryInstance& country) -> bool {
			return state.set_factory_closed(building_type, country, closed);
		}
	);
}

bool GameActionManager::VariantVisitor::operator() (set_factory_subsidised_argument_t const& argument) const {
	const auto [country_index, province_index, building_type_index, subsidised] = argument;
	return execute_factory_action(
		instance_manager, country_index, province_index, building_type_index,
		[subsidised = subsidised](State& state, BuildingType const& building_type, CountryInstance& country) -> bool {
			return state.set_factory_subsidised(building_type, country, subsidised);
		}
	);
}

bool GameActionManager::VariantVisitor::operator() (set_factory_priority_argument_t const& argument) const {
	const auto [country_index, province_index, building_type_index, priority] = argument;
	return execute_factory_action(
		instance_manager, country_index, province_index, building_type_index,
		[priority = priority](State& state, BuildingType const& building_type, CountryInstance& country) -> bool {
			return state.set_factory_hiring_priority(
				building_type, country,
				static_cast<uint8_t>(std::clamp<int64_t>(priority, 0, FactoryProducer::MAX_HIRING_PRIORITY))
			);
		}
	);
}

// Budget
bool GameActionManager::VariantVisitor::operator() (set_strata_tax_argument_t const& argument) const {
	const auto [country_index, strata_index, tax_rate] = argument;
	CountryInstance& country = instance_manager.get_country_instance_manager().get_country_instance_by_index(country_index);

	Strata const* strata = instance_manager.definition_manager.get_pop_manager().get_strata_by_index(strata_index);

	if (OV_unlikely(strata == nullptr)) {
		spdlog::error_s("GAME_ACTION_SET_STRATA_TAX called with invalid strata index: {}", strata_index);
		return false;
	}

	country.set_strata_tax_rate_slider_value(*strata, tax_rate);
	return false;
}

bool GameActionManager::VariantVisitor::operator() (set_army_spending_argument_t const& argument) const {
	const auto [country_index, spending] = argument;
	CountryInstance& country = instance_manager.get_country_instance_manager().get_country_instance_by_index(country_index);

	country.set_army_spending_slider_value(spending);
	return false;
}

bool GameActionManager::VariantVisitor::operator() (set_navy_spending_argument_t const& argument) const {
	const auto [country_index, spending] = argument;
	CountryInstance& country = instance_manager.get_country_instance_manager().get_country_instance_by_index(country_index);

	country.set_navy_spending_slider_value(spending);
	return false;
}

bool GameActionManager::VariantVisitor::operator() (set_construction_spending_argument_t const& argument) const {
	const auto [country_index, spending] = argument;
	CountryInstance& country = instance_manager.get_country_instance_manager().get_country_instance_by_index(country_index);

	country.set_construction_spending_slider_value(spending);
	return false;
}

bool GameActionManager::VariantVisitor::operator() (set_education_spending_argument_t const& argument) const {
	const auto [country_index, spending] = argument;
	CountryInstance& country = instance_manager.get_country_instance_manager().get_country_instance_by_index(country_index);

	country.set_education_spending_slider_value(spending);
	return false;
}

bool GameActionManager::VariantVisitor::operator() (set_administration_spending_argument_t const& argument) const {
	const auto [country_index, spending] = argument;
	CountryInstance& country = instance_manager.get_country_instance_manager().get_country_instance_by_index(country_index);

	country.set_administration_spending_slider_value(spending);
	return false;
}

bool GameActionManager::VariantVisitor::operator() (set_social_spending_argument_t const& argument) const {
	const auto [country_index, spending] = argument;
	CountryInstance& country = instance_manager.get_country_instance_manager().get_country_instance_by_index(country_index);

	country.set_social_spending_slider_value(spending);
	return false;
}

bool GameActionManager::VariantVisitor::operator() (set_military_spending_argument_t const& argument) const {
	const auto [country_index, spending] = argument;
	CountryInstance& country = instance_manager.get_country_instance_manager().get_country_instance_by_index(country_index);

	country.set_military_spending_slider_value(spending);
	return false;
}

bool GameActionManager::VariantVisitor::operator() (set_tariff_rate_argument_t const& argument) const {
	const auto [country_index, tariff_rate] = argument;
	CountryInstance& country = instance_manager.get_country_instance_manager().get_country_instance_by_index(country_index);

	country.set_tariff_rate_slider_value(tariff_rate);
	return false;
}

// Technology
bool GameActionManager::VariantVisitor::operator() (start_research_argument_t const& argument) const {
	const auto [country_index, technology_index] = argument;
	CountryInstance& country = instance_manager.get_country_instance_manager().get_country_instance_by_index(country_index);

	Technology const* technology = instance_manager.definition_manager
		.get_research_manager()
		.get_technology_manager()
		.get_technology_by_index(technology_index);

	if (OV_unlikely(technology == nullptr)) {
		spdlog::error_s("GAME_ACTION_START_RESEARCH called with invalid technology index: {}", technology_index);
		return false;
	}

	Technology const* old_research = country.get_current_research_untracked();

	country.start_research(*technology, instance_manager.get_today());

	return old_research != country.get_current_research_untracked();
}

// Politics

// Population

// Trade
bool GameActionManager::VariantVisitor::operator() (set_good_automated_argument_t const& argument) const {
	const auto [country_index, good_index, new_is_automated] = argument;
	CountryInstance& country = instance_manager.get_country_instance_manager().get_country_instance_by_index(country_index);

	GoodInstance const* good = instance_manager.get_good_instance_manager().get_good_instance_by_index(good_index);

	if (OV_unlikely(good == nullptr)) {
		spdlog::error_s("GAME_ACTION_SET_GOOD_AUTOMATED called with invalid good index: {}", good_index);
		return false;
	}

	CountryInstance::good_data_t& good_data = country.get_good_data(*good);

	const bool old_automated = good_data.is_automated;

	good_data.is_automated = new_is_automated;

	return old_automated != good_data.is_automated;
}

bool GameActionManager::VariantVisitor::operator() (set_good_trade_order_argument_t const& argument) const {
	const auto [country_index, good_index, new_is_selling, new_cutoff] = argument;
	CountryInstance& country = instance_manager.get_country_instance_manager().get_country_instance_by_index(country_index);

	GoodInstance const* good = instance_manager.get_good_instance_manager().get_good_instance_by_index(good_index);

	if (OV_unlikely(good == nullptr)) {
		spdlog::error_s("GAME_ACTION_SET_GOOD_TRADE_ORDER called with invalid good index: {}", good_index);
		return false;
	}

	CountryInstance::good_data_t& good_data = country.get_good_data(*good);

	if (OV_unlikely(good_data.is_automated)) {
		spdlog::error_s(
			"GAME_ACTION_SET_GOOD_TRADE_ORDER called for automated good! Country: {}, good: {}",
			country, *good
		);
		return false;
	}

	const bool old_is_selling = good_data.is_selling;
	const fixed_point_t old_stockpile_cutoff = good_data.stockpile_cutoff;

	good_data.is_selling = new_is_selling;
	good_data.stockpile_cutoff = new_cutoff;

	if (good_data.stockpile_cutoff.is_negative()) {
		spdlog::error_s(
			"GAME_ACTION_SET_GOOD_TRADE_ORDER called with negative stockpile cutoff {} for {} good \"{}\" in country \"{}\". Setting to 0.",
			good_data.stockpile_cutoff,
			*good,
			good_data.is_selling ? "selling" : "buying",
			country
		);
		good_data.stockpile_cutoff = 0;
	}

	return old_is_selling != good_data.is_selling || old_stockpile_cutoff != good_data.stockpile_cutoff;
}

// Diplomacy

// Military
bool GameActionManager::VariantVisitor::operator() (create_leader_argument_t const& argument) const {
	const auto [country_index, unit_branch] = argument;
	CountryInstance& country = instance_manager.get_country_instance_manager().get_country_instance_by_index(country_index);

	if (country.get_create_leader_count() < 1) {
		spdlog::error_s(
			"GAME_ACTION_CREATE_LEADER called for country \"{}\" without enough leadership points ({:.2}) to create any leaders!",
			country, country.get_leadership_point_stockpile()
		);
		return false;
	}

	return instance_manager.get_unit_instance_manager().create_leader(
		country,
		unit_branch,
		instance_manager.get_today()
	);
}

bool GameActionManager::VariantVisitor::operator() (set_use_leader_argument_t const& argument) const {
	const auto [unique_id, new_should_use] = argument;

	LeaderInstance* leader = instance_manager.get_unit_instance_manager().get_leader_instance_by_unique_id(unique_id);

	if (OV_unlikely(leader == nullptr)) {
		spdlog::error_s("GAME_ACTION_SET_USE_LEADER called with invalid leader unique id: {}", unique_id);
		return false;
	}

	const bool old_use = leader->get_can_be_used();

	leader->set_can_be_used(new_should_use);

	return old_use != leader->get_can_be_used();
}

// Group id 0 takes the leader away from the group they lead
bool GameActionManager::VariantVisitor::operator() (assign_leader_argument_t const& argument) const {
	const auto [country_index, leader_id, group_id] = argument;
	return instance_manager.get_unit_instance_manager().assign_leader(
		instance_manager.get_country_instance_manager().get_country_instance_by_index(country_index), leader_id, group_id
	);
}

bool GameActionManager::VariantVisitor::operator() (set_auto_create_leaders_argument_t const& argument) const {
	const auto [country_index, new_should_auto_create] = argument;
	CountryInstance& country = instance_manager.get_country_instance_manager().get_country_instance_by_index(country_index);

	const bool old_auto_create = country.get_auto_create_leaders();
	country.set_auto_create_leaders(new_should_auto_create);
	return old_auto_create != country.get_auto_create_leaders();
}

bool GameActionManager::VariantVisitor::operator() (set_auto_assign_leaders_argument_t const& argument) const {
	const auto [country_index, new_should_auto_assign] = argument;
	CountryInstance& country = instance_manager.get_country_instance_manager().get_country_instance_by_index(country_index);

	const bool old_auto_assign = country.get_auto_assign_leaders();
	country.set_auto_assign_leaders(new_should_auto_assign);
	return old_auto_assign != country.get_auto_assign_leaders();
}

bool GameActionManager::VariantVisitor::operator() (set_mobilise_argument_t const& argument) const {
	const auto [country_index, new_is_mobilised] = argument;
	CountryInstance& country = instance_manager.get_country_instance_manager().get_country_instance_by_index(country_index);

	const bool old_mobilise = country.is_mobilised();
	country.set_mobilised(new_is_mobilised);
	return old_mobilise != country.is_mobilised();
}

// Pop id 0 means any suitable pop
bool GameActionManager::VariantVisitor::operator() (start_land_unit_recruitment_argument_t const& argument) const {
	const auto [country_index, regiment_type_index, province_index, pop_id_in_province] = argument;

	RegimentType const* const regiment_type = instance_manager.definition_manager
		.get_military_manager()
		.get_unit_type_manager()
		.get_regiment_type_by_index(regiment_type_index);
	if (OV_unlikely(regiment_type == nullptr)) {
		spdlog::error_s("GAME_ACTION_START_LAND_UNIT_RECRUITMENT called with invalid regiment type index: {}", regiment_type_index);
		return false;
	}

	ProvinceInstance* province = instance_manager
		.get_map_instance()
		.get_province_instance_by_index(province_index);
	if (OV_unlikely(province == nullptr)) {
		spdlog::error_s("GAME_ACTION_START_LAND_UNIT_RECRUITMENT called with invalid province index: {}", province_index);
		return false;
	}

	return instance_manager.get_recruitment_manager().recruit_regiment(
		instance_manager.get_country_instance_manager().get_country_instance_by_index(country_index), *regiment_type,
		*province, pop_id_in_province
	);
}

// The last argument is whether to go there after the current path instead of straight away
bool GameActionManager::VariantVisitor::operator() (move_unit_group_argument_t const& argument) const {
	const auto [country_index, group_id, province_index, append] = argument;
	CountryInstance const& country =
		instance_manager.get_country_instance_manager().get_country_instance_by_index(country_index);

	ProvinceInstance* const destination = instance_manager.get_map_instance().get_province_instance_by_index(province_index);
	if (OV_unlikely(destination == nullptr)) {
		spdlog::error_s("GAME_ACTION_MOVE_UNIT_GROUP called with invalid province index: {}", province_index);
		return false;
	}

	return instance_manager.get_unit_instance_manager().move_group(
		instance_manager.get_map_instance(), country, group_id, *destination, append, instance_manager.get_today()
	);
}

bool GameActionManager::VariantVisitor::operator() (split_unit_group_argument_t const& argument) const {
	const auto [country_index, group_id] = argument;
	return instance_manager.get_unit_instance_manager().split_group(
		instance_manager.get_country_instance_manager().get_country_instance_by_index(country_index), group_id
	);
}

bool GameActionManager::VariantVisitor::operator() (merge_unit_groups_argument_t const& argument) const {
	const auto [country_index, target_id, source_id] = argument;
	return instance_manager.get_unit_instance_manager().merge_groups(
		instance_manager.get_country_instance_manager().get_country_instance_by_index(country_index), target_id, source_id
	);
}

bool GameActionManager::VariantVisitor::operator() (transfer_unit_argument_t const& argument) const {
	const auto [country_index, unit_id, companion_id] = argument;
	return instance_manager.get_unit_instance_manager().transfer_unit(
		instance_manager.get_country_instance_manager().get_country_instance_by_index(country_index), unit_id, companion_id
	);
}

// The province can be any in the demanded state, and is only looked at if the demand is about a state
static State const* get_demanded_state(InstanceManager& instance_manager, war_demand_t demand, province_index_t province_index) {
	if (demand != war_demand_t::TAKE_STATE) {
		return nullptr;
	}
	ProvinceInstance const* const province = instance_manager.get_map_instance().get_province_instance_by_index(province_index);
	return province != nullptr ? province->get_state() : nullptr;
}

bool GameActionManager::VariantVisitor::operator() (declare_war_argument_t const& argument) const {
	const auto [country_index, target_index, demand, province_index] = argument;
	CountryInstanceManager& countries = instance_manager.get_country_instance_manager();
	return instance_manager.get_war_manager().declare_war(
		countries.get_country_instance_by_index(country_index), countries.get_country_instance_by_index(target_index),
		demand, get_demanded_state(instance_manager, demand, province_index)
	);
}

bool GameActionManager::VariantVisitor::operator() (add_war_goal_argument_t const& argument) const {
	const auto [country_index, war_id, target_index, demand, province_index] = argument;
	CountryInstanceManager& countries = instance_manager.get_country_instance_manager();
	return instance_manager.get_war_manager().add_war_goal(
		war_id, countries.get_country_instance_by_index(country_index),
		countries.get_country_instance_by_index(target_index), demand,
		get_demanded_state(instance_manager, demand, province_index)
	);
}

// The last country is the rival of actions which need one, and the same as the first for all others
bool GameActionManager::VariantVisitor::operator() (diplomatic_action_argument_t const& argument) const {
	const auto [country_index, target_index, action, rival_index] = argument;
	CountryInstanceManager& countries = instance_manager.get_country_instance_manager();
	return instance_manager.get_diplomacy_manager().act(
		action, countries.get_country_instance_by_index(country_index),
		countries.get_country_instance_by_index(target_index),
		needs_rival(action) ? &countries.get_country_instance_by_index(rival_index) : nullptr
	);
}

bool GameActionManager::VariantVisitor::operator() (set_influence_priority_argument_t const& argument) const {
	const auto [country_index, target_index, priority] = argument;
	CountryInstanceManager& countries = instance_manager.get_country_instance_manager();
	return instance_manager.get_diplomacy_manager().set_influence_priority(
		countries.get_country_instance_by_index(country_index), countries.get_country_instance_by_index(target_index), priority
	);
}

bool GameActionManager::VariantVisitor::operator() (propose_deal_argument_t const& argument) const {
	const auto [country_index, target_index, deal] = argument;
	CountryInstanceManager& countries = instance_manager.get_country_instance_manager();
	return instance_manager.get_diplomacy_manager().propose_deal(
		countries.get_country_instance_by_index(country_index), countries.get_country_instance_by_index(target_index), deal
	);
}

bool GameActionManager::VariantVisitor::operator() (repay_loans_argument_t const& argument) const {
	const auto [borrower_index, lender_index] = argument;
	CountryInstanceManager& countries = instance_manager.get_country_instance_manager();
	return instance_manager.get_diplomacy_manager().repay_loans(
		countries.get_country_instance_by_index(borrower_index), countries.get_country_instance_by_index(lender_index)
	);
}

bool GameActionManager::VariantVisitor::operator() (start_justification_argument_t const& argument) const {
	const auto [country_index, target_index, demand, province_index] = argument;
	CountryInstanceManager& countries = instance_manager.get_country_instance_manager();
	return instance_manager.get_diplomacy_manager().start_justification(
		countries.get_country_instance_by_index(country_index), countries.get_country_instance_by_index(target_index),
		demand, get_demanded_state(instance_manager, demand, province_index)
	);
}

bool GameActionManager::VariantVisitor::operator() (cancel_justification_argument_t const& argument) const {
	const auto [country_index, target_index] = argument;
	CountryInstanceManager& countries = instance_manager.get_country_instance_manager();
	return instance_manager.get_diplomacy_manager().cancel_justification(
		countries.get_country_instance_by_index(country_index), countries.get_country_instance_by_index(target_index)
	);
}

bool GameActionManager::VariantVisitor::operator() (offer_peace_argument_t const& argument) const {
	const auto [country_index, war_id, receiver_index, terms] = argument;
	CountryInstanceManager& countries = instance_manager.get_country_instance_manager();
	return instance_manager.get_war_manager().offer_peace(
		war_id, countries.get_country_instance_by_index(country_index),
		countries.get_country_instance_by_index(receiver_index), terms
	);
}

// The country answers an offer which the sender made
bool GameActionManager::VariantVisitor::operator() (answer_peace_offer_argument_t const& argument) const {
	const auto [country_index, war_id, sender_index, accept] = argument;
	CountryInstanceManager& countries = instance_manager.get_country_instance_manager();
	return instance_manager.get_war_manager().answer_peace_offer(
		war_id, countries.get_country_instance_by_index(sender_index),
		countries.get_country_instance_by_index(country_index), accept
	);
}

bool GameActionManager::VariantVisitor::operator() (start_ship_construction_argument_t const& argument) const {
	const auto [country_index, ship_type_index, province_index] = argument;

	ShipType const* const ship_type = instance_manager.definition_manager
		.get_military_manager()
		.get_unit_type_manager()
		.get_ship_type_by_index(ship_type_index);
	if (OV_unlikely(ship_type == nullptr)) {
		spdlog::error_s("GAME_ACTION_START_SHIP_CONSTRUCTION called with invalid ship type index: {}", ship_type_index);
		return false;
	}

	ProvinceInstance* province = instance_manager.get_map_instance().get_province_instance_by_index(province_index);
	if (OV_unlikely(province == nullptr)) {
		spdlog::error_s("GAME_ACTION_START_SHIP_CONSTRUCTION called with invalid province index: {}", province_index);
		return false;
	}

	return instance_manager.get_recruitment_manager().build_ship(
		instance_manager.get_country_instance_manager().get_country_instance_by_index(country_index), *ship_type, *province
	);
}

bool GameActionManager::VariantVisitor::operator() (cancel_unit_recruitment_argument_t const& argument) const {
	const auto [country_index, recruitment_id] = argument;
	return instance_manager.get_recruitment_manager().cancel(
		instance_manager.get_country_instance_manager().get_country_instance_by_index(country_index), recruitment_id
	);
}
