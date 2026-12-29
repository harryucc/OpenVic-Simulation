#pragma once

#include <optional>
#include <string_view>

#include "openvic-simulation/core/object/FixedPoint.hpp"
#include "openvic-simulation/scripts/ConditionalWeight.hpp"
#include "openvic-simulation/types/OrderedContainers.hpp"

namespace OpenVic {
	struct CountryInstance;
	struct InstanceManager;
	struct ProvinceInstance;
	struct State;

	// What a condition is checked against, only the pointer for the current kind of scope is set.
	struct condition_scope_t {
		CountryInstance* country = nullptr;
		State* state = nullptr;
		ProvinceInstance* province = nullptr;

		static condition_scope_t from_country(CountryInstance& country) {
			return { .country = &country };
		}
	};

	/* Checks parsed conditions against the current state of the game.
	 *
	 * Not every condition is supported, as some depend on parts of the game which don't exist yet. These evaluate to
	 * std::nullopt, and so does everything whose result depends on them. For example "OR = { [true] [unknown] }" is true
	 * while "NOT = { [unknown] }" is unknown. Callers decide what an unknown result means for them.
	 *
	 * Reads other countries and provinces, so it must not run at the same time as anything that changes them. */
	struct ConditionEvaluator {
		// Identifiers of the conditions which couldn't be evaluated so far, each one is only logged once.
		using unsupported_conditions_t = string_set_t;

	private:
		InstanceManager& instance_manager;
		const condition_scope_t this_scope;
		const condition_scope_t from_scope;
		unsupported_conditions_t* unsupported_conditions;

		std::optional<bool> evaluate_all(ConditionNode const& group, condition_scope_t const& scope) const;
		std::optional<bool> evaluate_any(ConditionNode const& group, condition_scope_t const& scope) const;
		std::optional<bool> evaluate_supported(ConditionNode const& node, condition_scope_t const& scope) const;

		std::optional<bool> evaluate_group(
			ConditionNode const& node, std::string_view identifier, condition_scope_t const& scope
		) const;
		std::optional<bool> evaluate_country(
			ConditionNode const& node, std::string_view identifier, CountryInstance& country
		) const;
		std::optional<bool> evaluate_country_key_item(ConditionNode const& node, CountryInstance& country) const;
		std::optional<bool> evaluate_province(
			ConditionNode const& node, std::string_view identifier, ProvinceInstance& province
		) const;

		// The country named by the condition's value, which can be a tag, THIS or FROM
		CountryInstance* get_value_country(ConditionNode const& node) const;

	public:
		ConditionEvaluator(
			InstanceManager& new_instance_manager,
			condition_scope_t const& new_this_scope,
			condition_scope_t const& new_from_scope = {},
			unsupported_conditions_t* new_unsupported_conditions = nullptr
		);

		std::optional<bool> evaluate(ConditionNode const& node, condition_scope_t const& scope) const;
		// Evaluates the whole script in THIS scope
		std::optional<bool> evaluate(ConditionScript const& script) const;

		// Modifiers with an unknown condition are ignored
		template<conditional_weight_type_t TYPE>
		fixed_point_t evaluate_weight(ConditionalWeight<TYPE> const& weight) const {
			fixed_point_t result = weight.get_base();
			const auto apply = [this, &result](condition_weight_t const& item) -> bool {
				if (!evaluate(item.second).value_or(false)) {
					return false;
				}
				if constexpr (conditional_weight_type_is_additive(TYPE)) {
					result += item.first;
				} else {
					result *= item.first;
				}
				return true;
			};
			for (condition_weight_item_t const& item : weight.get_condition_weight_items()) {
				if (condition_weight_t const* single = std::get_if<condition_weight_t>(&item)) {
					apply(*single);
				} else {
					// Only the first modifier which applies counts in a group
					for (condition_weight_t const& group_item : std::get<condition_weight_group_t>(item)) {
						if (apply(group_item)) {
							break;
						}
					}
				}
			}
			return result;
		}
	};
}
