#pragma once

#include "openvic-simulation/core/object/Date.hpp"
#include "openvic-simulation/core/object/FixedPoint.hpp"

namespace OpenVic {
	struct MapInstance;
	struct MarketInstance;
	struct Pop;
	struct PopDeps;
	struct PopManager;
	struct PopType;

	// How many days a pop could live like the other type from the cash it has
	fixed_point_t calculate_days_of_wealth(Pop const& pop, fixed_point_t daily_needs_cost);

	/* The part of a pop which moves up to a type that can invest, such as capitalists, in one month. Whoever has the money
	 * can do it, but it's easier for pops which are already in the same strata, such as aristocrats. */
	fixed_point_t calculate_monthly_promotion_share(Pop const& pop, PopType const& target, fixed_point_t days_of_wealth);

	// Victoria 2's own conditions for promotion are loaded but can't be evaluated, so these are our own rules.
	void tick_social_mobility(
		MapInstance& map_instance,
		PopManager const& pop_manager,
		PopDeps const& pop_deps,
		Date today
	);
}
