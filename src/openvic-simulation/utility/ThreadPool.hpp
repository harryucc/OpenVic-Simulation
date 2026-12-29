#pragma once

#include <array>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <thread>

#include "openvic-simulation/population/PopValuesFromProvince.hpp"
#include "openvic-simulation/core/memory/Vector.hpp"
#include "openvic-simulation/core/object/Date.hpp"
#include "openvic-simulation/core/portable/ForwardableSpan.hpp"
#include "openvic-simulation/core/random/RandomGenerator.hpp"
#include "openvic-simulation/population/PopValuesFromProvince.hpp"
#include "openvic-simulation/types/TypedIndices.hpp"

namespace OpenVic {
	struct GameRulesManager;
	struct GoodDefinition;
	struct GoodInstanceManager;
	struct CountryInstance;
	struct GoodInstance;
	struct InstanceManager;
	struct ModifierEffectCache;
	struct PopsDefines;
	struct ProductionTypeManager;
	struct MarketInstance;
	struct StateSet;
	struct Strata;
	
	//bundle work so they always have the same rng regardless of hardware concurrency
	struct WorkBundle {
	public:
		RandomU32 random_number_generator;
		forwardable_span<CountryInstance> countries_chunk;
		forwardable_span<GoodInstance> goods_chunk;
		forwardable_span<ProvinceInstance> provinces_chunk;

		constexpr WorkBundle() {}

		WorkBundle(
			RandomU32::state_type rng_state,
			forwardable_span<CountryInstance> new_countries_chunk,
			forwardable_span<GoodInstance> new_goods_chunk,
			forwardable_span<ProvinceInstance> new_provinces_chunk
		) : random_number_generator { rng_state },
			countries_chunk { new_countries_chunk },
			goods_chunk { new_goods_chunk },
			provinces_chunk { new_provinces_chunk }
			{}
	};

	struct ThreadPool {
	private:
		enum struct work_t : uint8_t {
			NONE,
			GOOD_EXECUTE_ORDERS,
			PROVINCE_INITIALISE_FOR_NEW_GAME,
			PROVINCE_TICK,
			PROVINCE_UPDATE_GAMESTATE,
			STATE_TICK,
			COUNTRY_TICK_BEFORE_MAP,
			COUNTRY_TICK_AFTER_MAP
		};

		constexpr static std::size_t WORK_BUNDLE_COUNT = 32;
		std::array<WorkBundle, WORK_BUNDLE_COUNT> all_work_bundles;
		memory::vector<std::thread> threads;
		memory::vector<work_t> work_per_thread;
		std::mutex thread_mutex, completed_mutex;
		std::condition_variable thread_condition, completed_condition;
		std::atomic<std::size_t> active_work_count = 0;
		std::atomic<std::size_t> next_work_bundle = 0;
		bool is_cancellation_requested = false;
		Date const& current_date;
		//only set during process_province_gamestate_updates
		InstanceManager const* instance_manager_for_gamestate_update = nullptr;

		//only set during process_state_ticks, as states are created after the thread pool
		forwardable_span<StateSet> state_sets_to_tick;
		MarketInstance* market_instance_for_state_ticks = nullptr;

		void loop_until_cancelled(
			work_t& work_type,
			GameRulesManager const& game_rules_manager,
			GoodInstanceManager const& good_instance_manager,
			ModifierEffectCache const& modifier_effect_cache,
			PopsDefines const& pop_defines,
			ProductionTypeManager const& production_type_manager,
			forwardable_span<const CountryInstance> country_keys,
			const good_index_t good_count,
			const strata_index_t strata_count
		);
		//threads take bundles one at a time, so slow bundles or slow cores don't leave the other threads idle
		WorkBundle* take_work_bundle();
		void await_completion();
		void process_work(const work_t work_type);

	public:
		ThreadPool(Date const& new_current_date);
		~ThreadPool();

		void initialise_threadpool(
			GameRulesManager const& game_rules_manager,
			GoodInstanceManager const& good_instance_manager,
			ModifierEffectCache const& modifier_effect_cache,
			PopsDefines const& pop_defines,
			ProductionTypeManager const& production_type_manager,
			const strata_index_t strata_count,
			forwardable_span<GoodInstance> goods,
			forwardable_span<CountryInstance> countries,
			forwardable_span<ProvinceInstance> provinces
		);

		void process_good_execute_orders();
		void process_province_ticks();
		void process_state_ticks(forwardable_span<StateSet> state_sets, MarketInstance& market_instance);
		void process_province_gamestate_updates(InstanceManager const& instance_manager);
		void process_province_initialise_for_new_game();
		void process_country_ticks_before_map();
		void process_country_ticks_after_map();
	};
}