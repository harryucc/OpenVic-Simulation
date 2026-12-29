#include "InventionDiscovery.hpp"

#include <algorithm>

#include "openvic-simulation/core/random/RandomGenerator.hpp"
#include "openvic-simulation/country/CountryInstance.hpp"
#include "openvic-simulation/DefinitionManager.hpp"
#include "openvic-simulation/InstanceManager.hpp"
#include "openvic-simulation/research/Invention.hpp"
#include "openvic-simulation/utility/Logger.hpp"

using namespace OpenVic;

InventionDiscoveryManager::InventionDiscoveryManager(InstanceManager& new_instance_manager)
	: instance_manager { new_instance_manager } {}

invention_status_t OpenVic::calculate_invention_status(ConditionEvaluator const& evaluator, Invention const& invention) {
	return {
		.is_possible = evaluator.evaluate(invention.get_limit()).value_or(false),
		.monthly_chance = std::clamp(
			evaluator.evaluate_weight(invention.get_chance()), fixed_point_t::_0, fixed_point_t(100)
		)
	};
}

fixed_point_t OpenVic::calculate_shared_prestige(const fixed_point_t shared_prestige, const size_t earlier_discoverers) {
	fixed_point_t share = shared_prestige;
	for (size_t index = 0; index < earlier_discoverers && share > 1; ++index) {
		share = std::max(share / 2, fixed_point_t::_1);
	}
	return share;
}

void InventionDiscoveryManager::discover(CountryInstance& country, Invention const& invention, const Date today) const {
	ModifierEffectCache const& modifier_effect_cache =
		instance_manager.definition_manager.get_modifier_manager().get_modifier_effect_cache();

	const fixed_point_t shared_prestige = invention.get_effect(*modifier_effect_cache.get_shared_prestige());
	if (shared_prestige > 0) {
		size_t earlier_discoverers = 0;
		for (CountryInstance const& other : instance_manager.get_country_instance_manager().get_country_instances()) {
			earlier_discoverers += other.exists() && other.is_invention_unlocked(invention);
		}
		country.gain_prestige(calculate_shared_prestige(shared_prestige, earlier_discoverers));
	}

	country.discover_invention(invention, today);

	if (!country.is_ai()) {
		SPDLOG_INFO("{} discovered the invention {}", country, invention);
	}
}

void InventionDiscoveryManager::tick(const Date today) {
	if (!today.is_month_start()) {
		return;
	}

	InventionManager const& invention_manager =
		instance_manager.definition_manager.get_research_manager().get_invention_manager();

	for (CountryInstance& country : instance_manager.get_country_instance_manager().get_country_instances()) {
		if (!country.exists() || country.is_rebel_country()) {
			continue;
		}

		// The same country in the same month always gets the same random values, so games stay reproducible.
		// The constant keeps them different from the ones the AI uses for its decisions.
		RandomU32 generator {
			((static_cast<std::uint64_t>(type_safe::get(country.index)) << 32)
				^ static_cast<std::uint64_t>((today - Date {}).to_int())) + 0x9E3779B97F4A7C15
		};
		const ConditionEvaluator evaluator {
			instance_manager, condition_scope_t::from_country(country), {}, &unsupported_conditions
		};

		for (Invention const& invention : invention_manager.get_inventions()) {
			if (country.is_invention_unlocked(invention)) {
				continue;
			}
			const invention_status_t status = calculate_invention_status(evaluator, invention);
			if (!status.is_possible || status.monthly_chance <= 0) {
				continue;
			}
			if (fixed_point_t(static_cast<int32_t>(generator() % 10000)) / 100 < status.monthly_chance) {
				discover(country, invention, today);
			}
		}
	}
}
