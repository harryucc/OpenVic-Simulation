#include "FactoryProducer.hpp"

#include <algorithm>
#include <numeric>

#include "openvic-simulation/core/error/ErrorMacros.hpp"
#include "openvic-simulation/core/object/FixedPoint/Math.hpp"
#include "openvic-simulation/country/CountryInstance.hpp"
#include "openvic-simulation/economy/BuildingType.hpp"
#include "openvic-simulation/economy/GoodDefinition.hpp"
#include "openvic-simulation/economy/GoodInstance.hpp"
#include "openvic-simulation/economy/production/ProductionType.hpp"
#include "openvic-simulation/economy/trading/BuyUpToOrder.hpp"
#include "openvic-simulation/economy/trading/MarketInstance.hpp"
#include "openvic-simulation/economy/trading/MarketSellOrder.hpp"
#include "openvic-simulation/modifier/ModifierEffectCache.hpp"
#include "openvic-simulation/utility/Logger.hpp"

using namespace OpenVic;

// How fast a factory uses less or more of its capacity when it's losing or making money
static constexpr fixed_point_t ACTIVITY_CHANGE_PER_DAY = fixed_point_t(1) / 40;
// A profitable factory without inputs keeps this much in use, so it notices when the goods are for sale again
static constexpr fixed_point_t MIN_ACTIVITY_WITHOUT_INPUTS = fixed_point_t(1) / 10;
// The output lost without any maintenance goods
static constexpr fixed_point_t MAX_MAINTENANCE_PENALTY = fixed_point_t(1) / 4;
// How much yesterday's sales change what a factory expects to sell
static constexpr fixed_point_t SALES_WEIGHT = fixed_point_t(1) / 5;
// How fast an unused factory gets more confident that there are customers again
static constexpr fixed_point_t CONFIDENCE_GAIN_PER_DAY = fixed_point_t(1) / 60;
// Buys slightly more than was needed today, as the number of workers changes
static constexpr fixed_point_t PURCHASE_FACTOR = fixed_point_t(11) / 10;

FactoryProducer::FactoryProducer(
	BuildingType const& building_type, const building_level_t level, const fixed_point_t new_budget
) : building { building_type, level }, production_type { *building_type.production_type }, budget { new_budget } {
	// Some goods are needed for both production and maintenance
	const auto get_input = [this](GoodDefinition const* good) -> input_t& {
		for (input_t& input : inputs) {
			if (input.good == good) {
				return input;
			}
		}
		return inputs.emplace_back(input_t { .good = good });
	};
	inputs.reserve(production_type.input_goods.size() + production_type.maintenance_requirements.size());
	for (auto const& [good, quantity] : production_type.input_goods) {
		get_input(good).production_quantity = quantity;
	}
	for (auto const& [good, quantity] : production_type.maintenance_requirements) {
		get_input(good).maintenance_quantity = quantity;
	}
	employees_per_job.resize(production_type.get_jobs().size(), 0);
}

fixed_point_t FactoryProducer::calculate_starting_budget(
	ProductionType const& production_type, MarketInstance const& market_instance
) {
	fixed_point_t daily_costs = 0;
	for (auto const* goods : { &production_type.input_goods, &production_type.maintenance_requirements }) {
		for (auto const& [good, quantity] : *goods) {
			daily_costs += quantity * market_instance.get_good_instance(good->index).get_price();
		}
	}
	return daily_costs * DAYS_OF_COSTS_TO_KEEP;
}

fixed_point_t FactoryProducer::estimate_profit_margin(
	ProductionType const& production_type, MarketInstance const& market_instance
) {
	const fixed_point_t costs = calculate_starting_budget(production_type, market_instance) / DAYS_OF_COSTS_TO_KEEP;
	const fixed_point_t revenue = production_type.base_output_quantity
		* market_instance.get_good_instance(production_type.output_good.index).get_price();
	return costs > 0 ? (revenue - costs) / costs : revenue;
}

bool FactoryProducer::is_built() const {
	return building.get_level() > building_level_t(0);
}

bool FactoryProducer::is_operating() const {
	return is_built() && !closed;
}

int64_t FactoryProducer::get_max_employee_count() const {
	return static_cast<int64_t>(type_safe::get(building.get_level())) * type_safe::get(production_type.base_workforce_size);
}

int64_t FactoryProducer::get_wanted_employee_count() const {
	return is_operating() ? fp::multiply_truncate(get_max_employee_count(), activity) : 0;
}

int64_t FactoryProducer::get_total_employee_count() const {
	return std::accumulate(employees_per_job.begin(), employees_per_job.end(), int64_t { 0 });
}

fixed_point_t FactoryProducer::get_average_profit() const {
	return std::accumulate(profit_history.begin(), profit_history.end(), fixed_point_t { 0 }) / DAYS_OF_HISTORY;
}

void FactoryProducer::set_closed(const bool new_closed) {
	closed = new_closed;
	if (!closed) {
		activity = 1;
	}
}

void FactoryProducer::set_subsidised(const bool new_subsidised) {
	subsidised = new_subsidised;
	subsidy_needed = 0;
}

void FactoryProducer::set_hiring_priority(const uint8_t new_hiring_priority) {
	hiring_priority = std::min(new_hiring_priority, MAX_HIRING_PRIORITY);
}

void FactoryProducer::add_to_budget(const fixed_point_t money) {
	budget += money;
}

void FactoryProducer::add_subsidies(const fixed_point_t money) {
	budget += money;
	subsidies_yesterday = money;
	subsidy_needed = 0;
}

fixed_point_t FactoryProducer::take_budget() {
	const fixed_point_t money = budget;
	budget = 0;
	return money;
}

bool FactoryProducer::start_construction(CountryInstance& actor, const project_sponsor_t sponsor) {
	if (!building.start_expansion(actor, sponsor)) {
		return false;
	}
	construction_payer_nullable = &actor;
	return true;
}

void FactoryProducer::cancel_construction() {
	if (construction_payer_nullable != nullptr) {
		construction_payer_nullable->remove_construction_project(building.get_construction_project());
		construction_payer_nullable = nullptr;
	}
	building.cancel_expansion();
}

void FactoryProducer::after_buy(void* actor, BuyResult const& buy_result) {
	if (buy_result.quantity_bought <= 0) {
		return;
	}

	FactoryProducer& factory = *static_cast<FactoryProducer*>(actor);
	for (input_t& input : factory.inputs) {
		if (input.good->index == buy_result.good_index) {
			input.bought = buy_result.quantity_bought;
			input.spent = buy_result.money_spent_total;
			if (factory.country_to_report_economy_nullable != nullptr) {
				input.spent += factory.country_to_report_economy_nullable->apply_tariff(buy_result.money_spent_on_imports);
			}
			return;
		}
	}
}

void FactoryProducer::after_sell(
	void* actor, SellResult const& sell_result, memory::vector<fixed_point_t>& reusable_vector
) {
	FactoryProducer& factory = *static_cast<FactoryProducer*>(actor);
	factory.revenue_yesterday = sell_result.money_gained;
	// What isn't sold is lost, the same as for farms and mines
	factory.unsold_quantity_yesterday = factory.output_quantity_yesterday - sell_result.quantity_sold;
}

void FactoryProducer::collect_market_results() {
	budget += revenue_yesterday;
	for (input_t& input : inputs) {
		input.stockpile += input.bought;
		budget -= input.spent;
		input.bought = input.spent = 0;
	}
	// Rounding may have made the goods cost slightly more than was kept for them
	budget = std::max(budget, fixed_point_t::_0);

	if (is_built()) {
		profit_history[profit_history_next] = revenue_yesterday - input_costs_yesterday - wages_yesterday;
		profit_history_next = (profit_history_next + 1) % DAYS_OF_HISTORY;
	}
}

void FactoryProducer::clear_employees() {
	std::fill(employees_per_job.begin(), employees_per_job.end(), 0);
}

void FactoryProducer::hire(const size_t job_index, const int64_t count) {
	employees_per_job[job_index] += count;
}

fixed_point_t FactoryProducer::get_price_with_tariff(
	MarketInstance const& market_instance, GoodDefinition const& good
) const {
	const fixed_point_t price = market_instance.get_max_next_price(good.index);
	// Not everything is imported, but that is only known after buying
	return country_to_report_economy_nullable == nullptr
		? price
		: price + price * std::max(
			country_to_report_economy_nullable->effective_tariff_rate.get_untracked(), fixed_point_t::_0
		);
}

FactoryProducer::payout_t FactoryProducer::produce_and_trade(
	factory_state_values_t const& state_values,
	MarketInstance& market_instance,
	const pop_sum_t owner_count,
	const pop_sum_t state_population,
	const fixed_point_t minimum_wages,
	memory::vector<fixed_point_t>& reusable_vector
) {
	const fixed_point_t last_profit = revenue_yesterday - input_costs_yesterday - wages_yesterday;
	if (output_quantity_yesterday > 0) {
		const fixed_point_t sold_proportion = std::clamp(
			fixed_point_t::_1 - unsold_quantity_yesterday / output_quantity_yesterday, fixed_point_t::_0, fixed_point_t::_1
		);
		expected_sales += (sold_proportion - expected_sales) * SALES_WEIGHT;
	} else {
		expected_sales = std::min(expected_sales + CONFIDENCE_GAIN_PER_DAY, fixed_point_t::_1);
	}
	revenue_yesterday = output_quantity_yesterday = unsold_quantity_yesterday = input_costs_yesterday = wages_yesterday = 0;
	subsidies_yesterday = subsidy_needed = 0;
	country_to_report_economy_nullable = state_values.country_to_report_economy_nullable;

	if (!is_operating()) {
		return {};
	}

	/* 1. How well it works today */
	CountryInstance const& owner = state_values.owner;
	ModifierEffectCache::good_effects_t const& good_effects =
		state_values.modifier_effect_cache.get_good_effects(production_type.output_good);
	fixed_point_t input_multiplier = fixed_point_t::_1 + state_values.input_modifier
		+ owner.get_modifier_effect_value(*good_effects.get_factory_goods_input());
	fixed_point_t output_multiplier = fixed_point_t::_1 + state_values.output_modifier
		+ owner.get_modifier_effect_value(*good_effects.get_factory_goods_output());
	const fixed_point_t throughput_multiplier = fixed_point_t::_1 + state_values.throughput_modifier
		+ owner.get_modifier_effect_value(*good_effects.get_factory_goods_throughput());
	fixed_point_t throughput_from_workers = 0;
	fixed_point_t output_from_workers = 1;

	if (production_type.owner.has_value() && state_population > pop_sum_t(0)) {
		Job const& owner_job = *production_type.owner;
		const fixed_point_t effect = owner_job.effect_multiplier * fp::from_fraction(owner_count, state_population);
		switch (owner_job.effect_type) {
			using enum Job::effect_t;
		case INPUT: input_multiplier += effect; break;
		case OUTPUT: output_multiplier += effect; break;
		case THROUGHPUT: throughput_from_workers += effect; break;
		}
	}

	const int64_t max_employee_count = std::max<int64_t>(get_max_employee_count(), 1);
	const std::span<const Job> jobs = production_type.get_jobs();
	for (size_t job_index = 0; job_index < jobs.size(); ++job_index) {
		Job const& job = jobs[job_index];
		const fixed_point_t effect =
			job.effect_multiplier * fp::from_fraction(employees_per_job[job_index], max_employee_count);
		switch (job.effect_type) {
			using enum Job::effect_t;
		case INPUT: input_multiplier += effect; break;
		case OUTPUT: output_from_workers += effect; break;
		case THROUGHPUT: throughput_from_workers += effect; break;
		}
	}
	// Enough capitalists and technologies could otherwise make something out of nothing
	input_multiplier = std::max(input_multiplier, fixed_point_t(1) / 10);
	output_multiplier = std::max(output_multiplier, fixed_point_t::_0) * output_from_workers;

	const fixed_point_t throughput = type_safe::get(building.get_level())
		* std::max(throughput_multiplier, fixed_point_t::_0) * throughput_from_workers;

	/* 2. Produce with what was bought */
	input_satisfaction = 1;
	fixed_point_t maintenance_satisfaction = 1;
	const fixed_point_t maintenance_multiplier = std::max(
		fixed_point_t::_1 + state_values.maintenance_modifier, fixed_point_t::_0
	);
	for (input_t const& input : inputs) {
		const fixed_point_t needed = input.production_quantity * input_multiplier * throughput;
		if (needed > input.stockpile) {
			input_satisfaction = std::min(input_satisfaction, input.stockpile / needed);
		}
	}

	bool are_all_inputs_available = true;
	fixed_point_t full_daily_costs = 0;
	fixed_point_t purchase_costs = 0;
	for (input_t& input : inputs) {
		GoodDefinition const& good = *input.good;
		const fixed_point_t needed_for_production = input.production_quantity * input_multiplier * throughput;
		const fixed_point_t needed_for_maintenance = input.maintenance_quantity * maintenance_multiplier * throughput;
		input.needed_today = needed_for_production + needed_for_maintenance;

		const fixed_point_t used_for_production = std::min(needed_for_production * input_satisfaction, input.stockpile);
		const fixed_point_t used_for_maintenance =
			std::min(needed_for_maintenance * input_satisfaction, input.stockpile - used_for_production);
		if (needed_for_maintenance > 0 && input_satisfaction > 0) {
			maintenance_satisfaction = std::min(
				maintenance_satisfaction, used_for_maintenance / std::max(
					needed_for_maintenance * input_satisfaction, fixed_point_t::epsilon
				)
			);
		}
		const fixed_point_t used = used_for_production + used_for_maintenance;
		input.stockpile -= used;
		input_costs_yesterday += used * market_instance.get_good_instance(good.index).get_price();

		const bool is_available = market_instance.get_is_available(good.index);
		are_all_inputs_available &= is_available || input.production_quantity == 0;
		if (is_available) {
			const fixed_point_t price = get_price_with_tariff(market_instance, good);
			full_daily_costs += input.needed_today * price;
			purchase_costs += std::max(input.needed_today * PURCHASE_FACTOR - input.stockpile, fixed_point_t::_0) * price;
		}

		if (country_to_report_economy_nullable != nullptr) {
			if (used > 0) {
				country_to_report_economy_nullable->report_input_consumption(production_type, good.index, used);
			}
			if (input.needed_today > 0) {
				country_to_report_economy_nullable->report_input_demand(production_type, good.index, input.needed_today);
			}
		}
	}

	const fixed_point_t output_per_throughput = production_type.base_output_quantity * output_multiplier;
	const fixed_point_t output_quantity = output_per_throughput * throughput * input_satisfaction
		* (fixed_point_t::_1 - MAX_MAINTENANCE_PENALTY * (fixed_point_t::_1 - maintenance_satisfaction));
	if (output_quantity > 0) {
		output_quantity_yesterday = output_quantity;
		if (country_to_report_economy_nullable != nullptr) {
			country_to_report_economy_nullable->report_output(production_type, output_quantity);
		}
		market_instance.place_market_sell_order(
			{
				production_type.output_good.index,
				country_to_report_economy_nullable == nullptr
					? std::nullopt
					: std::optional<country_index_t> { country_to_report_economy_nullable->index },
				output_quantity,
				this,
				after_sell
			},
			reusable_vector
		);
	}

	// A factory which does little also keeps enough to start again
	const fixed_point_t costs_to_keep = std::max(
		(full_daily_costs + minimum_wages) * DAYS_OF_COSTS_TO_KEEP,
		type_safe::get(building.get_level()) * calculate_starting_budget(production_type, market_instance)
	);

	/* 3. Use more or less of the factory tomorrow. Based on prices instead of the money it made,
	 * so that a factory which isn't used knows when to start again. */
	const fixed_point_t output_price = market_instance.get_good_instance(production_type.output_good.index).get_price();
	const bool is_profitable =
		output_per_throughput * throughput * expected_sales * output_price >= full_daily_costs + minimum_wages;
	if (!are_all_inputs_available || (is_profitable && input_satisfaction < fixed_point_t::_0_50)) {
		activity = std::max(activity - ACTIVITY_CHANGE_PER_DAY, std::min(activity, MIN_ACTIVITY_WITHOUT_INPUTS));
	} else if (is_profitable || subsidised) {
		activity = std::min(activity + ACTIVITY_CHANGE_PER_DAY, fixed_point_t::_1);
	} else {
		activity = std::max(activity - ACTIVITY_CHANGE_PER_DAY, fixed_point_t::_0);
	}
	// Doing less when money runs low means that it never runs out, so the factory can always recover
	const fixed_point_t budget_for_full_activity = costs_to_keep / 2;
	if (!subsidised && budget < budget_for_full_activity) {
		activity = std::min(activity, budget / budget_for_full_activity);
	}

	/* 4. Buy the inputs for tomorrow, which comes before paying anyone */
	const fixed_point_t purchase_budget = std::min(budget, purchase_costs);
	const std::optional<country_index_t> country_index_optional = country_to_report_economy_nullable == nullptr
		? std::nullopt
		: std::optional<country_index_t> { country_to_report_economy_nullable->index };
	if (purchase_budget > 0) {
		for (input_t const& input : inputs) {
			GoodDefinition const& good = *input.good;
			const fixed_point_t max_quantity = input.needed_today * PURCHASE_FACTOR - input.stockpile;
			if (max_quantity <= 0 || !market_instance.get_is_available(good.index)) {
				continue;
			}
			// Without enough money it buys the same part of everything
			const fixed_point_t quantity = purchase_budget == purchase_costs
				? max_quantity
				: max_quantity * (purchase_budget / purchase_costs);
			if (quantity <= 0) {
				continue;
			}
			market_instance.place_buy_up_to_order({
				good.index,
				country_index_optional,
				quantity,
				market_instance.get_max_money_to_allocate_to_buy_quantity(good.index, quantity),
				this,
				after_buy
			});
		}
	}

	/* 5. Pay the workers and owners */
	fixed_point_t available = budget - purchase_budget;
	if (subsidised) {
		subsidy_needed = std::max(purchase_costs + minimum_wages - budget, fixed_point_t::_0);
	}

	payout_t payout {};
	payout.minimum_wages = wages_yesterday = std::min(available, minimum_wages);
	available -= payout.minimum_wages;

	const fixed_point_t surplus = available + purchase_budget - costs_to_keep;
	payout.shared_profit = std::clamp(std::max(surplus, last_profit / 2), fixed_point_t::_0, available);
	budget -= payout.minimum_wages + payout.shared_profit;

	return payout;
}
