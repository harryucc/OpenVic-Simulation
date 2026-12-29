#pragma once

#include <cstddef>
#include <optional>

#include "openvic-simulation/core/object/Date.hpp"
#include "openvic-simulation/core/object/FixedPoint.hpp"
#include "openvic-simulation/economy/ProjectSponsor.hpp"

namespace OpenVic {
	struct BuildingType;
	struct BuildingTypeManager;
	struct CountryInstance;
	struct CountryInstanceManager;
	struct MarketInstance;
	struct ModifierEffectCache;
	struct PopType;
	struct State;

	// What a person of this type needs for a day, for as many people as Pop::size_denominator because the needs of one
	// person are too small to calculate with. Goods nobody can buy yet aren't included.
	fixed_point_t calculate_daily_needs_cost(PopType const& pop_type, MarketInstance const& market_instance);

	struct factory_project_t {
		State* state;
		BuildingType const* building_type;
		bool is_expansion;
		// Building materials, and the money a new factory starts with
		fixed_point_t cost;
	};

	// The most promising factory which can be built or expanded with the budget and would find enough workers
	std::optional<factory_project_t> find_best_factory_project(
		CountryInstance& country,
		fixed_point_t budget,
		BuildingTypeManager const& building_type_manager,
		MarketInstance const& market_instance,
		project_sponsor_t sponsor
	);

	/* Once per month the capitalists of a country put together the money they don't need themselves and start the most
	 * promising factories and railroads with it. The price of the goods goes to the treasury, which then buys them for the
	 * project like it does for the government's own projects. */
	void tick_private_investment(
		CountryInstanceManager& country_instance_manager,
		BuildingTypeManager const& building_type_manager,
		MarketInstance const& market_instance,
		ModifierEffectCache const& modifier_effect_cache,
		Date today
	);
}
