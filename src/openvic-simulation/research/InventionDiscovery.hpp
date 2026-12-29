#pragma once

#include "openvic-simulation/core/object/Date.hpp"
#include "openvic-simulation/core/object/FixedPoint.hpp"
#include "openvic-simulation/scripts/ConditionEvaluator.hpp"

namespace OpenVic {
	struct CountryInstance;
	struct InstanceManager;
	struct Invention;

	struct invention_status_t {
		// Whether the country has what the invention needs, false if that can't be evaluated yet
		bool is_possible = false;
		// Chance to discover it each month once it is possible, in the range [0, 100]
		fixed_point_t monthly_chance;
	};

	/* Once a country has what an invention needs, which usually means the right technology, it has a chance to discover it at
	 * the start of every month. */
	struct InventionDiscoveryManager {
	private:
		InstanceManager& instance_manager;
		ConditionEvaluator::unsupported_conditions_t unsupported_conditions;

		void discover(CountryInstance& country, Invention const& invention, const Date today) const;

	public:
		InventionDiscoveryManager(InstanceManager& new_instance_manager);

		// Only does something on the first day of a month
		void tick(const Date today);
	};

	invention_status_t calculate_invention_status(ConditionEvaluator const& evaluator, Invention const& invention);

	/* Prestige is shared by order of discovery: all of it for the first country, half for the second, a quarter for the third
	 * and so on, but never less than 1. */
	fixed_point_t calculate_shared_prestige(const fixed_point_t shared_prestige, const size_t earlier_discoverers);
}
