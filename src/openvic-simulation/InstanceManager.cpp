#include "InstanceManager.hpp"

#include "openvic-simulation/DefinitionManager.hpp"
#include "openvic-simulation/console/ConsoleInstance.hpp"
#include "openvic-simulation/core/stl/containers/TypedSpan.hpp"
#include "openvic-simulation/economy/PrivateInvestment.hpp"
#include "openvic-simulation/misc/GameAction.hpp"
#include "openvic-simulation/population/FactoryRecruitment.hpp"
#include "openvic-simulation/population/SocialMobility.hpp"
#include "openvic-simulation/utility/Logger.hpp"

using namespace OpenVic;

InstanceManager::InstanceManager(
	GameRulesManager const& new_game_rules_manager,
	DefinitionManager const& new_definition_manager,
	gamestate_updated_func_t gamestate_updated_callback
) : thread_pool { today },
	definition_manager { new_definition_manager },
	game_action_manager { *this },
	country_ai_manager { *this, game_action_manager },
	invention_discovery_manager { *this },
	war_manager { *this, new_definition_manager },
	diplomacy_manager { *this, new_definition_manager },
	game_rules_manager { new_game_rules_manager },
	good_instance_manager {
		new_definition_manager.get_economy_manager().get_good_definition_manager(),
		new_game_rules_manager
	},
	market_instance {
		thread_pool,
		new_definition_manager.get_define_manager().get_country_defines(),
		good_instance_manager
	},
	artisanal_producer_deps {
		new_definition_manager.get_define_manager().get_economy_defines(),
		new_definition_manager.get_economy_manager().get_good_definition_manager().get_good_definitions(),
		new_definition_manager.get_modifier_manager().get_modifier_effect_cache()
	},
	country_instance_deps {
		new_definition_manager.get_economy_manager().get_building_type_manager().get_building_types(),
		new_definition_manager.get_define_manager().get_country_defines(),
		country_relation_manager,
		new_definition_manager.get_crime_manager().get_crime_modifiers(),
		new_definition_manager.get_define_manager().get_end_date(),
		new_definition_manager.get_define_manager().get_diplomacy_defines(),
		new_definition_manager.get_define_manager().get_economy_defines(),
		new_definition_manager.get_politics_manager().get_ideology_manager().get_ideologies(),
		new_definition_manager.get_research_manager().get_invention_manager().get_inventions(),
		new_game_rules_manager,
		good_instance_manager.get_good_instances(),
		good_instance_manager,
		new_definition_manager.get_politics_manager().get_government_type_manager().get_government_types(),
		market_instance,
		new_definition_manager.get_define_manager().get_military_defines(),
		new_definition_manager.get_modifier_manager().get_modifier_effect_cache(),
		PopsAggregateDeps{
			ideology_index_t(
				new_definition_manager.get_politics_manager().get_ideology_manager().get_ideology_count()
			),
			party_policy_index_t(
				new_definition_manager.get_politics_manager().get_issue_manager().get_party_policy_count()
			),
			pop_type_index_t(
				new_definition_manager.get_pop_manager().get_pop_type_count()
			),
			reform_index_t(
				new_definition_manager.get_politics_manager().get_issue_manager().get_reform_count()
			),
			strata_index_t(
				new_definition_manager.get_pop_manager().get_strata_count()
			)
		},
		new_definition_manager.get_pop_manager().get_pop_types(),
		new_definition_manager.get_politics_manager().get_issue_manager().get_reform_groups(),
		new_definition_manager.get_military_manager().get_unit_type_manager().get_regiment_types(),
		new_definition_manager.get_military_manager().get_unit_type_manager().get_ship_types(),
		new_definition_manager.get_pop_manager().get_stratas(),
		new_definition_manager.get_research_manager().get_technology_manager().get_technologies(),
		new_definition_manager.get_military_manager().get_unit_type_manager()
	},
	pops_aggregate_deps {
			ideology_index_t(
				new_definition_manager.get_politics_manager().get_ideology_manager().get_ideology_count()
			),
			party_policy_index_t(
				new_definition_manager.get_politics_manager().get_issue_manager().get_party_policy_count()
			),
			pop_type_index_t(
				new_definition_manager.get_pop_manager().get_pop_type_count()
			),
			reform_index_t(
				new_definition_manager.get_politics_manager().get_issue_manager().get_reform_count()
			),
			strata_index_t(
				new_definition_manager.get_pop_manager().get_strata_count()
			)
		},
	pop_deps {
		artisanal_producer_deps,
		market_instance,
		pops_aggregate_deps
	},
	rgo_deps {
		market_instance,
		new_definition_manager.get_modifier_manager().get_modifier_effect_cache(),
		pop_type_index_t(new_definition_manager.get_pop_manager().get_pop_type_count())
	},
	province_instance_deps {
		new_definition_manager.get_economy_manager().get_building_type_manager(),
		new_game_rules_manager,
		pops_aggregate_deps,
		rgo_deps,
		new_definition_manager.get_pop_manager().get_stratas()
	},
	global_flags { "global" },
	country_instance_manager {
		new_definition_manager.get_define_manager().get_country_defines(),
		new_definition_manager.get_country_definition_manager(),
		country_instance_deps,
		good_instance_manager,
		new_definition_manager.get_define_manager().get_pops_defines(),
		new_definition_manager.get_pop_manager().get_pop_types(),
		new_definition_manager.get_military_manager().get_unit_type_manager().get_regiment_types(),
		thread_pool
	},
	unit_instance_manager {
		new_definition_manager.get_pop_manager().get_culture_manager(),
		new_definition_manager.get_military_manager().get_leader_trait_manager(),
		new_definition_manager.get_define_manager().get_military_defines(),
		new_definition_manager.get_economy_manager().get_building_type_manager(),
		new_definition_manager.get_modifier_manager().get_modifier_effect_cache()
	},
	recruitment_manager { unit_instance_manager },
	battle_manager {
		*this,
		new_definition_manager.get_define_manager().get_military_defines(),
		new_definition_manager.get_modifier_manager().get_modifier_effect_cache()
	},
	politics_instance_manager {
		*this,
		new_definition_manager.get_politics_manager().get_ideology_manager().get_ideologies()
	},
	map_instance {
		new_definition_manager.get_map_definition(),
		province_instance_deps,
		thread_pool
	},
	simulation_clock {
		[this]() -> void {
			queue_game_action<tick_argument_t>();
		},
		[this]() -> void {
			execute_game_actions();
			update_gamestate();
		}
	},
	console_instance { *this },
	gamestate_updated { gamestate_updated_callback ? std::move(gamestate_updated_callback) : []() {} } {}

InstanceManager::~InstanceManager() {
	await_background_tick();
}

void InstanceManager::set_gamestate_needs_update() {
	if (!currently_updating_gamestate) {
		gamestate_needs_update = true;
	} else {
		spdlog::error_s("Attempted to queue a gamestate update already updating the gamestate!");
	}
}

void InstanceManager::update_gamestate() {
	if (currently_updating_gamestate) {
		spdlog::error_s("Attempted to update gamestate while already updating gamestate!");
		return;
	}

	// If a background tick is running then the update stays queued until the tick is finished.
	if (!gamestate_needs_update || background_tick_in_flight) {
		return;
	}

	currently_updating_gamestate = true;

	SPDLOG_INFO("Update: {}", today);

	if (!gamestate_calculated) {
		calculate_gamestate();
	}
	gamestate_calculated = false;

	const tick_clock_t::time_point callback_start = tick_clock_t::now();
	gamestate_updated();
	gamestate_needs_update = false;

	// Updates without a tick, like pausing, aren't worth logging
	if (tick_durations.provinces > tick_clock_t::duration::zero()) {
		using std::chrono::duration_cast, std::chrono::milliseconds;
		SPDLOG_INFO(
			"Timings for {} in ms: countries {}, provinces {}, market {}, ai {}, gamestate {}, interface {}",
			today,
			duration_cast<milliseconds>(tick_durations.countries).count(),
			duration_cast<milliseconds>(tick_durations.provinces).count(),
			duration_cast<milliseconds>(tick_durations.market).count(),
			duration_cast<milliseconds>(tick_durations.ai).count(),
			duration_cast<milliseconds>(tick_durations.gamestate).count(),
			duration_cast<milliseconds>(tick_clock_t::now() - callback_start).count()
		);
		tick_durations = {};
	}

	currently_updating_gamestate = false;
}

void InstanceManager::calculate_gamestate() {
	update_modifier_sums();
	map_instance.update_gamestate(*this);
	country_instance_manager.update_gamestate(today, map_instance);
	unit_instance_manager.update_gamestate();
}

/* REQUIREMENTS:
 * SS-98, SS-101
 */
void InstanceManager::tick() {

	today++;

	SPDLOG_INFO("Tick: {}", today);

	if (ticks_run_in_background) {
		background_tick_done.store(false, std::memory_order_relaxed);
		background_tick_in_flight = true;
		background_tick_thread = std::thread { [this]() -> void {
			run_tick_work();
			background_tick_done.store(true, std::memory_order_release);
		} };
	} else {
		run_tick_work();
		gamestate_calculated = true;
	}
}

void InstanceManager::run_tick_work() {
	const tick_clock_t::time_point start = tick_clock_t::now();
	country_instance_manager.country_manager_tick_before_map();
	const tick_clock_t::time_point countries_done = tick_clock_t::now();
	map_instance.map_tick();
	const tick_clock_t::time_point provinces_done = tick_clock_t::now();
	market_instance.execute_orders();
	const tick_clock_t::time_point market_done = tick_clock_t::now();

	country_instance_manager.country_manager_tick_after_map();
	unit_instance_manager.tick(map_instance, today);
	battle_manager.tick();
	recruitment_manager.tick(today);
	for (CountryInstance& country : country_instance_manager.get_country_instances()) {
		unit_instance_manager.update_leaders(country, today);
	}
	war_manager.tick();
	diplomacy_manager.tick();

	if (today.is_month_start()) {
		market_instance.record_price_history();
	}

	invention_discovery_manager.tick(today);

	const tick_clock_t::time_point ai_start = tick_clock_t::now();
	country_ai_manager.tick(today);
	const tick_clock_t::time_point ai_done = tick_clock_t::now();

	// These change pops, so everything that is calculated from pops has to be updated afterwards
	tick_private_investment(
		country_instance_manager,
		definition_manager.get_economy_manager().get_building_type_manager(),
		market_instance,
		definition_manager.get_modifier_manager().get_modifier_effect_cache(),
		today
	);
	tick_social_mobility(map_instance, definition_manager.get_pop_manager(), pop_deps, today);
	tick_factory_recruitment(map_instance, definition_manager.get_pop_manager(), pop_deps, today);

	calculate_gamestate();

	tick_durations = {
		.countries = countries_done - start,
		.provinces = provinces_done - countries_done,
		.market = market_done - provinces_done,
		.ai = ai_done - ai_start,
		.gamestate = (tick_clock_t::now() - ai_done) + (ai_start - market_done)
	};
}

void InstanceManager::await_background_tick() const {
	if (background_tick_thread.joinable()) {
		background_tick_thread.join();
	}
}

void InstanceManager::complete_background_tick() {
	if (!background_tick_in_flight) {
		return;
	}

	await_background_tick();
	background_tick_in_flight = false;
	gamestate_calculated = true;
	set_gamestate_needs_update();
}

void InstanceManager::execute_game_actions() {
	if (currently_executing_game_actions) {
		spdlog::error_s("Attempted to execute game actions while already executing game actions!");
		return;
	}

	if (game_action_queue.empty()) {
		return;
	}

	currently_executing_game_actions = true;

	// Temporary gamestate/UI update trigger, to be replaced with a more sophisticated targeted system
	bool needs_gamestate_update = false;

	for (game_action_t const& game_action : game_action_queue) {
		// Only does something if an action was queued after a tick
		complete_background_tick();
		if (game_action_manager.execute_game_action(game_action)) {
			needs_gamestate_update = true;

			if (!std::holds_alternative<tick_argument_t>(game_action)) {
				gamestate_calculated = false;
			}
		}
	}

	game_action_queue.clear();

	if (needs_gamestate_update) {
		set_gamestate_needs_update();
	}

	currently_executing_game_actions = false;
}

bool InstanceManager::setup() {
	if (is_game_instance_setup()) {
		spdlog::error_s("Cannot setup game instance - already set up!");
		return false;
	}

	thread_pool.initialise_threadpool(
		game_rules_manager,
		good_instance_manager,
		definition_manager.get_modifier_manager().get_modifier_effect_cache(),
		definition_manager.get_define_manager().get_pops_defines(),
		definition_manager.get_economy_manager().get_production_type_manager(),
		strata_index_t(definition_manager.get_pop_manager().get_strata_count()),
		good_instance_manager.get_good_instances(),
		country_instance_manager.get_country_instances(),
		map_instance.get_province_instances()
	);

	game_instance_setup = true;

	return true;
}

bool InstanceManager::load_bookmark(Bookmark const& new_bookmark) {
	if (is_bookmark_loaded()) {
		spdlog::error_s("Cannot load bookmark - already loaded!");
		return false;
	}

	if (!is_game_instance_setup()) {
		spdlog::error_s("Cannot load bookmark - game instance not set up!");
		return false;
	}

	bookmark = &new_bookmark;

	SPDLOG_INFO("Loading bookmark {} with start date {}", bookmark->get_name(), bookmark->date);

	if (!definition_manager.get_define_manager().in_game_period(bookmark->date)) {
		spdlog::warn_s("Bookmark date {} is not in the game's time period!", bookmark->date);
	}

	today = bookmark->date;

	politics_instance_manager.setup_starting_ideologies();
	bool ret = map_instance.apply_history_to_provinces(
		definition_manager.get_history_manager().get_province_manager(), today,
		country_instance_manager,
		definition_manager.get_define_manager().get_military_defines(),
		pop_deps,
		definition_manager.get_pop_manager().get_pop_types(),
		definition_manager.get_politics_manager().get_issue_manager().get_reforms()
	);

	// It is important that province history is applied before country history as province history includes
	// generating pops which then have stats like literacy and consciousness set by country history.

	ret &= country_instance_manager.apply_history_to_countries(*this);

	ret &= map_instance.get_state_manager().generate_states(
		definition_manager.get_map_definition(),
		map_instance,
		pops_aggregate_deps,
		definition_manager.get_pop_manager().get_stratas(),
		definition_manager.get_pop_manager().get_pop_types()
	);

	map_instance.apply_history_to_states(
		definition_manager.get_history_manager().get_province_manager(), today,
		definition_manager.get_economy_manager().get_building_type_manager()
	);

	bool all_has_state = true;
	for (ProvinceInstance const& province_instance : map_instance.get_province_instances()) {
		if (!province_instance.province_definition.is_water() && OV_unlikely(province_instance.get_state() == nullptr)) {
			all_has_state = false;
			spdlog::error_s("Province {} has no state.", province_instance);
			continue;
		}
	}
	OV_ERR_FAIL_COND_V_MSG(!all_has_state, false, "At least one land province has no state");

	war_manager.apply_history();
	diplomacy_manager.setup_new_game();

	update_modifier_sums();
	map_instance.initialise_for_new_game(*this);
	country_instance_manager.update_gamestate(today, map_instance);
	market_instance.execute_orders();

	return ret;
}

bool InstanceManager::start_game_session() {
	if (is_game_session_started()) {
		spdlog::error_s("Cannot start game session - already started!");
		return false;
	}

	session_start = time(nullptr);
	simulation_clock.reset();
	set_gamestate_needs_update();

	game_session_started = true;

	return true;
}

bool InstanceManager::update_clock() {
	if (!is_game_session_started()) {
		spdlog::error_s("Cannot update clock - game session not started!");
		return false;
	}

	if (background_tick_in_flight) {
		if (!background_tick_done.load(std::memory_order_acquire)) {
			return true;
		}

		// The next day can only start on a later call, so any UI work deferred until after
		// this frame can read the finished day without waiting for another tick
		complete_background_tick();
		update_gamestate();
		return true;
	}

	ticks_run_in_background = true;
	simulation_clock.conditionally_advance_game();
	ticks_run_in_background = false;
	return true;
}

void InstanceManager::force_tick_and_update() {
	complete_background_tick();
	simulation_clock.force_advance_game();
}

bool InstanceManager::set_today_and_update(Date new_today) {
	if (!is_game_session_started()) {
		spdlog::error_s("Cannot update clock - game session not started!");
		return false;
	}

	complete_background_tick();
	today = new_today;
	gamestate_calculated = false;
	gamestate_needs_update = true;
	update_gamestate();
	return true;
}

void InstanceManager::update_modifier_sums() {
	// Calculate national country modifier sums first, then local province modifier sums, adding province contributions
	// to controller countries' modifier sums if each province has a controller. This results in every country having a
	// full copy of all the modifiers affecting them in their modifier sum, but provinces only having their directly/locally
	// applied modifiers in their modifier sum, hence requiring owner country modifier effect values to be looked up when
	// determining the value of a global effect on the province.
	country_instance_manager.update_modifier_sums(
		today, definition_manager.get_modifier_manager().get_static_modifier_cache()
	);
	map_instance.update_modifier_sums(
		today, definition_manager.get_modifier_manager().get_static_modifier_cache()
	);
}

bool InstanceManager::queue_game_action(game_action_t&& game_action) {
	if (currently_executing_game_actions) {
		spdlog::error_s("Attempted to queue a game action while already executing game actions!");
		return false;
	}

	game_action_queue.emplace_back(std::move(game_action));
	return true;
}
