#pragma once

#include <atomic>
#include <chrono>
#include <thread>
#include <utility>

#include <function2/function2.hpp>

#include "openvic-simulation/ai/CountryAI.hpp"
#include "openvic-simulation/console/ConsoleInstance.hpp"
#include "openvic-simulation/core/memory/Vector.hpp"
#include "openvic-simulation/core/object/Date.hpp"
#include "openvic-simulation/country/CountryInstanceDeps.hpp"
#include "openvic-simulation/country/CountryInstanceManager.hpp"
#include "openvic-simulation/diplomacy/CountryRelation.hpp"
#include "openvic-simulation/diplomacy/DiplomacyManager.hpp"
#include "openvic-simulation/diplomacy/War.hpp"
#include "openvic-simulation/economy/GoodInstance.hpp"
#include "openvic-simulation/economy/production/ArtisanalProducerDeps.hpp"
#include "openvic-simulation/economy/production/ResourceGatheringOperationDeps.hpp"
#include "openvic-simulation/economy/trading/MarketInstance.hpp"
#include "openvic-simulation/map/MapInstance.hpp"
#include "openvic-simulation/map/Mapmode.hpp"
#include "openvic-simulation/map/ProvinceInstanceDeps.hpp"
#include "openvic-simulation/military/UnitInstanceGroup.hpp"
#include "openvic-simulation/military/Battle.hpp"
#include "openvic-simulation/military/UnitRecruitment.hpp"
#include "openvic-simulation/misc/GameAction.hpp"
#include "openvic-simulation/misc/SimulationClock.hpp"
#include "openvic-simulation/politics/PoliticsInstanceManager.hpp"
#include "openvic-simulation/population/PopDeps.hpp"
#include "openvic-simulation/population/PopsAggregateDeps.hpp"
#include "openvic-simulation/research/InventionDiscovery.hpp"
#include "openvic-simulation/types/FlagStrings.hpp"
#include "openvic-simulation/utility/ThreadPool.hpp"

namespace OpenVic {

	struct DefinitionManager;
	struct Bookmark;

	struct InstanceManager {
		friend GameActionManager;

		using gamestate_updated_func_t = fu2::function_base<true, true, fu2::capacity_can_hold<void*>, false, false, void()>;

	private:
		ThreadPool thread_pool;

		CountryRelationManager PROPERTY_REF(country_relation_manager);
		const GameActionManager game_action_manager;
		CountryAIManager country_ai_manager;
		InventionDiscoveryManager invention_discovery_manager;
		WarManager PROPERTY_REF(war_manager);
		DiplomacyManager PROPERTY_REF(diplomacy_manager);
		GameRulesManager const& game_rules_manager;
		GoodInstanceManager PROPERTY_REF(good_instance_manager);
		MarketInstance PROPERTY_REF(market_instance);

		ArtisanalProducerDeps artisanal_producer_deps;
		CountryInstanceDeps country_instance_deps;
		PopsAggregateDeps pops_aggregate_deps;
		PopDeps pop_deps;
		ResourceGatheringOperationDeps rgo_deps;
		ProvinceInstanceDeps province_instance_deps;

		FlagStrings PROPERTY_REF(global_flags);

		CountryInstanceManager PROPERTY_REF(country_instance_manager);
		UnitInstanceManager PROPERTY_REF(unit_instance_manager);
		RecruitmentManager PROPERTY_REF(recruitment_manager);
		BattleManager PROPERTY_REF(battle_manager);
		PoliticsInstanceManager PROPERTY_REF(politics_instance_manager);
		/* Near the end so it is freed after other managers that may depend on it,
		 * e.g. if we want to remove military units from the province they're in when they're destructed. */
		MapInstance PROPERTY_REF(map_instance);
		SimulationClock PROPERTY_REF(simulation_clock);
		ConsoleInstance PROPERTY_REF(console_instance);

		bool PROPERTY_CUSTOM_PREFIX(game_instance_setup, is, false);
		bool PROPERTY_CUSTOM_PREFIX(game_session_started, is, false);

		time_t session_start = 0; /* SS-54, as well as allowing time-tracking */
		Bookmark const* PROPERTY(bookmark, nullptr);
		Date PROPERTY(today);
		gamestate_updated_func_t gamestate_updated;
		memory::vector<game_action_t> game_action_queue;
		bool gamestate_needs_update = false, currently_updating_gamestate = false, currently_executing_game_actions = false;

		// Ticks started by update_clock run on this thread, including the gamestate calculation that follows them, so the
		// caller can keep drawing frames. Only gamestate_updated is called on the caller's thread. This means signals of
		// simulation values can be emitted on this thread, so UI code must refresh in gamestate_updated instead.
		// Mutable as waiting for the thread doesn't change the state callers can observe.
		mutable std::thread background_tick_thread;
		std::atomic<bool> background_tick_done = false;
		bool background_tick_in_flight = false, ticks_run_in_background = false;
		// True if nothing changed since the gamestate was last calculated, so only gamestate_updated still has to be called
		bool gamestate_calculated = false;

		using tick_clock_t = std::chrono::steady_clock;
		struct tick_durations_t {
			tick_clock_t::duration countries {}, provinces {}, market {}, ai {}, gamestate {};
		} tick_durations;

		void run_tick_work();
		void calculate_gamestate();
		void complete_background_tick();

		void update_modifier_sums();
		void set_gamestate_needs_update();
		void update_gamestate();
		void tick();

		void execute_game_actions();

	public:
		DefinitionManager const& definition_manager;

		InstanceManager(
			GameRulesManager const& new_game_rules_manager,
			DefinitionManager const& new_definition_manager,
			gamestate_updated_func_t gamestate_updated_callback
		);
		~InstanceManager();

		// Blocks until no background thread is changing the simulation. Must be called before reading or changing anything
		// in the simulation between calls to update_clock. GameManager::get_instance_manager() does this for you.
		void await_background_tick() const;

		inline constexpr bool is_bookmark_loaded() const {
			return bookmark != nullptr;
		}

		bool setup();
		bool load_bookmark(Bookmark const& new_bookmark);
		bool start_game_session();
		// Never waits for a background tick, if one is still running then this does nothing.
		bool update_clock();
		void force_tick_and_update();

		bool set_today_and_update(Date new_today);

		template<typename T, typename... Args>
		bool queue_game_action(Args&&... args) {
			return queue_game_action(
				game_action_t(
					std::in_place_type<T>,
					std::forward<Args>(args)...
				)
			);
		}
		bool queue_game_action(game_action_t&& game_action);
	};
}
