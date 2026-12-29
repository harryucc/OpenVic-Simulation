#pragma once

#include <array>
#include <cstdint>

#include "openvic-simulation/core/memory/Vector.hpp"
#include "openvic-simulation/core/object/FixedPoint.hpp"
#include "openvic-simulation/economy/BuildingInstance.hpp"
#include "openvic-simulation/population/PopSum.hpp"
#include "openvic-simulation/utility/Getters.hpp"

namespace OpenVic {
	struct BuildingType;
	struct BuyResult;
	struct CountryInstance;
	struct GoodDefinition;
	struct MarketInstance;
	struct ModifierEffectCache;
	struct ProductionType;
	struct SellResult;

	// Everything that affects all factories of a state in the same way, so it only has to be looked up once per day.
	struct factory_state_values_t {
		CountryInstance const& owner;
		// Reports the economy and collects tariffs, there is none while the state is occupied under some game rules
		CountryInstance* country_to_report_economy_nullable;
		ModifierEffectCache const& modifier_effect_cache;
		fixed_point_t input_modifier, output_modifier, throughput_modifier, maintenance_modifier;
	};

	/* A factory belongs to a state, which hires the workers for all of its factories and pays them, see State::state_tick.
	 *
	 * Goods which were bought are used the day after, and the money from selling is counted the day after that. The money
	 * needed for that delay is kept in the budget, everything above it is paid out so that money keeps moving. */
	struct FactoryProducer {
		struct input_t {
			GoodDefinition const* good;
			// per level and day
			fixed_point_t production_quantity;
			fixed_point_t maintenance_quantity;

			fixed_point_t stockpile;
			fixed_point_t needed_today;
			// Filled in by the market. Every good has its own entry as the goods are traded in parallel.
			fixed_point_t bought;
			fixed_point_t spent;
		};

		// How the income is divided, the state passes it on to the pops
		struct payout_t {
			fixed_point_t minimum_wages;
			fixed_point_t shared_profit;
		};

		static constexpr uint8_t DAYS_OF_HISTORY = 7;
		static constexpr uint8_t MAX_HIRING_PRIORITY = 3;
		// How many days of costs a factory wants to have in cash
		static constexpr int32_t DAYS_OF_COSTS_TO_KEEP = 10;

	private:
		memory::vector<input_t> SPAN_PROPERTY(inputs);
		// In the order of the jobs of the production type
		memory::vector<int64_t> SPAN_PROPERTY(employees_per_job);
		CountryInstance* country_to_report_economy_nullable = nullptr;
		// Has the construction project in its list, possibly until a day after the building materials were gathered
		CountryInstance* construction_payer_nullable = nullptr;

		// The part of the factory which is in use, it goes down while producing would lose money
		fixed_point_t PROPERTY(activity, 1);
		bool PROPERTY_CUSTOM_PREFIX(closed, is, false);
		bool PROPERTY_CUSTOM_PREFIX(subsidised, is, false);
		uint8_t PROPERTY(hiring_priority, 0);

		fixed_point_t PROPERTY(budget);
		fixed_point_t PROPERTY(subsidy_needed);
		fixed_point_t PROPERTY(subsidies_yesterday);

		fixed_point_t PROPERTY(revenue_yesterday);
		fixed_point_t PROPERTY(output_quantity_yesterday);
		fixed_point_t PROPERTY(unsold_quantity_yesterday);
		fixed_point_t PROPERTY(input_costs_yesterday);
		fixed_point_t PROPERTY(wages_yesterday);
		// The part of the needed goods which it had, the scarcest good counts
		fixed_point_t PROPERTY(input_satisfaction, 1);

		// The part of its products which it expects to sell
		fixed_point_t PROPERTY(expected_sales, 1);

		std::array<fixed_point_t, DAYS_OF_HISTORY> profit_history {};
		uint8_t profit_history_next = 0;

		static void after_buy(void* actor, BuyResult const& buy_result);
		static void after_sell(void* actor, SellResult const& sell_result, memory::vector<fixed_point_t>& reusable_vector);

		fixed_point_t get_price_with_tariff(MarketInstance const& market_instance, GoodDefinition const& good) const;

	public:
		BuildingInstance building;
		ProductionType const& production_type;

		// The building type must have a production type
		FactoryProducer(BuildingType const& building_type, building_level_t level, fixed_point_t new_budget);
		// The market and the construction of the building keep pointers to it
		FactoryProducer(FactoryProducer const&) = delete;
		FactoryProducer(FactoryProducer&&) = delete;

		// What one level needs to keep in cash, which is also what a new factory starts with
		static fixed_point_t calculate_starting_budget(
			ProductionType const& production_type, MarketInstance const& market_instance
		);
		// Profit per unit of cost at today's prices, before the effects of workers and technologies
		static fixed_point_t estimate_profit_margin(
			ProductionType const& production_type, MarketInstance const& market_instance
		);

		[[nodiscard]] bool is_built() const;
		[[nodiscard]] bool is_operating() const;
		// The workers it has room for if everything is in use
		[[nodiscard]] int64_t get_max_employee_count() const;
		// The workers it wants today
		[[nodiscard]] int64_t get_wanted_employee_count() const;
		[[nodiscard]] int64_t get_total_employee_count() const;
		[[nodiscard]] fixed_point_t get_average_profit() const;

		void set_closed(bool new_closed);
		void set_subsidised(bool new_subsidised);
		void set_hiring_priority(uint8_t new_hiring_priority);
		void add_to_budget(fixed_point_t money);
		void add_subsidies(fixed_point_t money);
		// Returns all of the money
		[[nodiscard]] fixed_point_t take_budget();

		bool start_construction(CountryInstance& actor, project_sponsor_t sponsor = project_sponsor_t::GOVERNMENT);
		// Has to be called before the factory is destroyed
		void cancel_construction();

		// Adds what was sold and bought since the last tick
		void collect_market_results();
		void clear_employees();
		void hire(size_t job_index, int64_t count);
		// Uses the inputs, sells the products and buys the inputs for tomorrow.
		// minimum_wages is what all current workers should at least get.
		payout_t produce_and_trade(
			factory_state_values_t const& state_values,
			MarketInstance& market_instance,
			pop_sum_t owner_count,
			pop_sum_t state_population,
			fixed_point_t minimum_wages,
			memory::vector<fixed_point_t>& reusable_vector
		);
	};
}
