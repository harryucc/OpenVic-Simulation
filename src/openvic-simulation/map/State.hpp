#pragma once

#include <functional>

#include <fmt/base.h>

#include "openvic-simulation/core/memory/Colony.hpp"
#include "openvic-simulation/core/memory/FixedVector.hpp"
#include "openvic-simulation/core/memory/SmartPtr.hpp"
#include "openvic-simulation/core/memory/Vector.hpp"
#include "openvic-simulation/core/object/Date.hpp"
#include "openvic-simulation/core/object/FixedPoint.hpp"
#include "openvic-simulation/core/portable/ForwardableSpan.hpp"
#include "openvic-simulation/economy/BuildingLevel.hpp"
#include "openvic-simulation/economy/ProjectSponsor.hpp"
#include "openvic-simulation/economy/production/FactoryProducer.hpp"
#include "openvic-simulation/population/PopsAggregate.hpp"
#include "openvic-simulation/types/ColonyStatus.hpp"
#include "openvic-simulation/types/TypedIndices.hpp"
#include "openvic-simulation/utility/Getters.hpp"

namespace OpenVic {
	struct BaseIssue;
	struct BuildingType;
	struct CountryInstance;
	struct CountryParty;
	struct Culture;
	struct MapDefinition;
	struct MarketInstance;
	struct ModifierEffectCache;
	struct Pop;
	struct PopsAggregateDeps;
	struct PopType;
	struct ProvinceInstance;
	struct Religion;
	struct StateManager;
	struct StateSet;
	struct Strata;

	struct State : PopsAggregate {
		friend struct StateManager;

		static constexpr size_t MAX_FACTORY_COUNT = 8;
		// What a factory level adds to the industrial power, once the state has enough workers for all of its levels
		static constexpr int32_t MAX_INDUSTRIAL_POWER_PER_LEVEL = 4;

	private:
		CountryInstance* previous_country_ptr = nullptr;

		ProvinceInstance* PROPERTY_PTR(capital);
		memory::vector<std::reference_wrapper<ProvinceInstance>> SPAN_PROPERTY(provinces);
		colony_status_t PROPERTY(colony_status);
		fixed_point_t PROPERTY(industrial_power);
		bool PROPERTY_CUSTOM_PREFIX(coastal, is, false);

		memory::FixedVector<
			memory::vector<std::reference_wrapper<Pop>>,
			pop_type_index_t
		> SPAN_PROPERTY(pops_cache_by_type);

		// In the order they were built. The addresses can't change, see FactoryProducer.
		memory::vector<memory::unique_ptr<FactoryProducer>> SPAN_PROPERTY(factories);

		// Pops of one type which can work in the factories, used during a tick
		struct worker_pool_t {
			pop_type_index_t pop_type_index;
			int64_t available_count = 0;
			int64_t hired_count = 0;
			fixed_point_t income;
		};
		struct owner_pool_t {
			pop_type_index_t pop_type_index;
			fixed_point_t income;
		};
		struct factory_worker_t {
			std::reference_wrapper<Pop> pop;
			int64_t count;
		};
		memory::vector<factory_worker_t> factory_workers;

		void _update_country();
		void _cancel_factory_construction();
		void _hire(memory::vector<worker_pool_t>& worker_pools);
		void _pay_workers(memory::vector<worker_pool_t> const& worker_pools);
		void _pay_owners(memory::vector<owner_pool_t> const& owner_pools);

	public:
		StateSet const& state_set;

		State(
			StateSet const& new_state_set,
			ProvinceInstance* new_capital,
			memory::vector<std::reference_wrapper<ProvinceInstance>>&& new_provinces,
			colony_status_t new_colony_status,
			PopsAggregateDeps const& pops_aggregate_deps
		);
		State(State&&) = delete;
		State(State const&) = delete;
		State& operator=(State&&) = delete;
		State& operator=(State const&) = delete;

		memory::string get_identifier() const;
		CountryInstance* get_owner() const;

		constexpr bool is_colonial_state() const {
			return is_colonial(colony_status);
		}

		[[nodiscard]] FactoryProducer* get_factory(BuildingType const& building_type);
		[[nodiscard]] FactoryProducer const* get_factory(BuildingType const& building_type) const;

		// These check everything except for the costs
		[[nodiscard]] bool can_build_factory(
			BuildingType const& building_type, CountryInstance const& actor,
			project_sponsor_t sponsor = project_sponsor_t::GOVERNMENT
		) const;
		[[nodiscard]] bool can_expand_factory(
			BuildingType const& building_type, CountryInstance const& actor,
			project_sponsor_t sponsor = project_sponsor_t::GOVERNMENT
		) const;
		// Capitalists have to bring the money to the treasury before calling these two.
		// Pays for the first supplies of the factory straight away, the building materials are gathered over time
		bool build_factory(
			BuildingType const& building_type, CountryInstance& actor, MarketInstance const& market_instance, Date today,
			project_sponsor_t sponsor = project_sponsor_t::GOVERNMENT
		);
		bool expand_factory(
			BuildingType const& building_type, CountryInstance& actor,
			project_sponsor_t sponsor = project_sponsor_t::GOVERNMENT
		);
		bool set_factory_closed(BuildingType const& building_type, CountryInstance const& actor, bool closed);
		bool set_factory_subsidised(BuildingType const& building_type, CountryInstance const& actor, bool subsidised);
		bool set_factory_hiring_priority(BuildingType const& building_type, CountryInstance const& actor, uint8_t priority);
		// Also stops the construction of a new factory. Its money goes to the actor.
		bool destroy_factory(BuildingType const& building_type, CountryInstance& actor);
		// Adds the levels to a factory of the same type if there is one
		bool add_starting_factory(
			BuildingType const& building_type, building_level_t level, MarketInstance const& market_instance
		);

		// Has to run after the ticks of its provinces, as those reset how many pops are employed.
		// Only changes this state, so different states can tick at the same time.
		void state_tick(
			Date today,
			MarketInstance& market_instance,
			ModifierEffectCache const& modifier_effect_cache,
			memory::vector<fixed_point_t>& reusable_vector
		);
		void update_gamestate(Date today);
	};

	struct Region;

	struct StateSet {
		friend struct StateManager;

		using states_t = memory::colony<State>;

	private:
		states_t PROPERTY(states);

	public:
		Region const& region;

		StateSet(Region const& new_region);

		size_t get_state_count() const;
		[[nodiscard]] states_t& get_mutable_states() {
			return states;
		}

		void state_tick(
			Date today,
			MarketInstance& market_instance,
			ModifierEffectCache const& modifier_effect_cache,
			memory::vector<fixed_point_t>& reusable_vector
		);
		void update_gamestate(Date today);
	};

	struct MapInstance;

	/* Contains all current states.*/
	struct StateManager {
	private:
		memory::vector<StateSet> SPAN_PROPERTY(state_sets);

		bool add_state_set(
			MapInstance& map_instance, Region const& region,
			PopsAggregateDeps const& pops_aggregate_deps,
			forwardable_span<const Strata> strata_keys,
			forwardable_span<const PopType> pop_type_keys
		);

	public:
		/* Creates states from current province gamestate & regions, sets province state value.
		 * After this function, the `regions` property is unmanaged and must be carefully updated and
		 * validated by functions that modify it. */
		bool generate_states(
			MapDefinition const& map_definition,
			MapInstance& map_instance,
			PopsAggregateDeps const& pops_aggregate_deps,
			forwardable_span<const Strata> strata_keys,
			forwardable_span<const PopType> pop_type_keys
		);

		void reset();

		[[nodiscard]] forwardable_span<StateSet> get_mutable_state_sets() {
			return state_sets;
		}

		void update_gamestate(Date today);
	};
}

template<>
struct fmt::formatter<OpenVic::State> : fmt::formatter<string_view> {
	format_context::iterator format(OpenVic::State const& state, fmt::format_context& ctx) const;
};
