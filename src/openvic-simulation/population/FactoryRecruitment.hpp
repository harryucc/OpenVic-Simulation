#pragma once

#include <cstdint>

#include "openvic-simulation/core/object/Date.hpp"

namespace OpenVic {
	struct MapInstance;
	struct PopDeps;
	struct PopManager;
	struct ProductionType;
	struct State;

	/* How many people a new level of a factory of this type could find in the state within a year or so: jobless factory
	 * workers and people from farms and mines, minus the ones that the state's other factories still need. */
	int64_t count_potential_factory_workers(State const& state, ProductionType const& production_type);

	/* People from farms and mines become factory workers when the factories of their state have free jobs which nobody of
	 * the right type is left for. Victoria 2's own conditions for this can't be evaluated, so these are our own rules. */
	void tick_factory_recruitment(
		MapInstance& map_instance,
		PopManager const& pop_manager,
		PopDeps const& pop_deps,
		Date today
	);
}
