#include "SocialMobility.hpp"

#include <algorithm>
#include <cstdint>
#include <functional>

#include "openvic-simulation/core/memory/Vector.hpp"
#include "openvic-simulation/core/object/FixedPoint/Math.hpp"
#include "openvic-simulation/core/random/RandomGenerator.hpp"
#include "openvic-simulation/country/CountryInstance.hpp"
#include "openvic-simulation/economy/PrivateInvestment.hpp"
#include "openvic-simulation/economy/trading/MarketInstance.hpp"
#include "openvic-simulation/map/MapInstance.hpp"
#include "openvic-simulation/map/ProvinceInstance.hpp"
#include "openvic-simulation/map/State.hpp"
#include "openvic-simulation/population/Pop.hpp"
#include "openvic-simulation/population/PopDeps.hpp"
#include "openvic-simulation/population/PopManager.hpp"
#include "openvic-simulation/population/PopType.hpp"

using namespace OpenVic;

static constexpr int32_t DAYS_BETWEEN_PROMOTIONS = 30;
static constexpr int32_t DAYS_OF_WEALTH_NEEDED_SAME_STRATA = 30;
static constexpr int32_t DAYS_OF_WEALTH_NEEDED = 90;
static constexpr fixed_point_t MONTHLY_SHARE_SAME_STRATA = fixed_point_t(1) / 100;
static constexpr fixed_point_t MONTHLY_SHARE = fixed_point_t(2) / 1000;
// Being richer than needed speeds it up, but only this much
static constexpr int32_t MAX_WEALTH_FACTOR = 3;
// One capitalist for every hundred people, without this a rich country would end up with nobody to do the work
static constexpr int32_t PEOPLE_PER_INVESTOR = 100;

fixed_point_t OpenVic::calculate_days_of_wealth(Pop const& pop, const fixed_point_t daily_needs_cost) {
	// Only keeps the calculation from overflowing, nobody is that rich
	static constexpr fixed_point_t MAX_CASH = 10000000;

	if (daily_needs_cost <= 0 || pop.get_size() <= 0) {
		return 0;
	}
	return fp::mul_div(
		std::clamp(pop.get_cash().get_copy_of_value(), fixed_point_t::_0, MAX_CASH), Pop::size_denominator, pop.get_size()
	) / daily_needs_cost;
}

fixed_point_t OpenVic::calculate_monthly_promotion_share(
	Pop const& pop, PopType const& target, const fixed_point_t days_of_wealth
) {
	PopType const& type = pop.get_type();
	if (type == target || type.is_slave || type.can_invest) {
		return 0;
	}
	const bool is_same_strata = type.strata == target.strata;
	const int32_t days_needed = is_same_strata ? DAYS_OF_WEALTH_NEEDED_SAME_STRATA : DAYS_OF_WEALTH_NEEDED;
	if (days_of_wealth < days_needed) {
		return 0;
	}
	const fixed_point_t wealth_factor = std::min(days_of_wealth / days_needed, fixed_point_t(MAX_WEALTH_FACTOR));
	return (is_same_strata ? MONTHLY_SHARE_SAME_STRATA : MONTHLY_SHARE) * wealth_factor
		* (fixed_point_t::_1 + pop.get_literacy()) / 2;
}

static void promote_pops_in_province(
	ProvinceInstance& province, PopManager const& pop_manager, PopDeps const& pop_deps, RandomU32& random_number_generator
) {
	for (Pop& pop : province.get_mutable_pops()) {
		pop.clear_size_changes();
	}

	State* const state = province.get_state();
	if (state == nullptr || province.get_owner() == nullptr || province.is_occupied() || state->is_colonial_state()) {
		return;
	}

	memory::vector<std::reference_wrapper<Pop>> pops;
	for (PopType const& target : pop_manager.get_pop_types()) {
		if (!target.can_invest) {
			continue;
		}
		const fixed_point_t daily_needs_cost = calculate_daily_needs_cost(target, pop_deps.market_instance);
		int64_t free_places = type_safe::get(state->get_total_population()) / PEOPLE_PER_INVESTOR
			- type_safe::get(state->get_population_by_type()[target.index]);

		ProvinceInstance* const state_capital = state->get_capital();
		ProvinceInstance& destination =
			target.state_capital_only && state_capital != nullptr && state_capital->get_owner() == province.get_owner()
				? *state_capital
				: province;

		// Adding a pop to a colony invalidates its end but not its elements, so a loop over the colony itself could run past
		// the end. That's why the pops are collected first.
		pops.clear();
		for (Pop& pop : province.get_mutable_pops()) {
			pops.push_back(pop);
		}
		for (Pop& pop : pops) {
			const fixed_point_t share =
				calculate_monthly_promotion_share(pop, target, calculate_days_of_wealth(pop, daily_needs_cost));
			if (share <= 0) {
				continue;
			}
			// Small pops would never change if this was always rounded down
			const fixed_point_t exact_count = share * type_safe::get(pop.get_size());
			int64_t count = exact_count.floor<int64_t>();
			if (fixed_point_t(static_cast<int32_t>(random_number_generator() % 1000)) / 1000 < exact_count - exact_count.floor()) {
				++count;
			}
			// Armies keep pointers to pops, so they never become empty
			count = std::min({ count, free_places, static_cast<int64_t>(type_safe::get(pop.get_size())) - 1 });
			if (count > 0) {
				destination.add_people_from(pop, target, pop_size_t(static_cast<int32_t>(count)), pop_deps);
				free_places -= count;
			}
		}
	}
}

void OpenVic::tick_social_mobility(
	MapInstance& map_instance, PopManager const& pop_manager, PopDeps const& pop_deps, const Date today
) {
	const int64_t day = (today - Date {}).to_int();
	for (ProvinceInstance& province : map_instance.get_province_instances()) {
		const uint32_t province_index = type_safe::get(province.index);
		// Spread the provinces over the month so that no single day has to do all the work
		if ((day + province_index) % DAYS_BETWEEN_PROMOTIONS != 0 || province.get_pop_count() == 0) {
			continue;
		}
		// The same province on the same day always gets the same random values, so games stay reproducible
		RandomU32 random_number_generator { (static_cast<uint64_t>(province_index) << 32) ^ static_cast<uint64_t>(day) };
		promote_pops_in_province(province, pop_manager, pop_deps, random_number_generator);
	}
}
