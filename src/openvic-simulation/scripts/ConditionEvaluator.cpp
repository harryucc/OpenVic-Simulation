#include "ConditionEvaluator.hpp"

#include <algorithm>
#include <ranges>

#include "openvic-simulation/country/CountryInstance.hpp"
#include "openvic-simulation/DefinitionManager.hpp"
#include "openvic-simulation/InstanceManager.hpp"
#include "openvic-simulation/map/ProvinceInstance.hpp"
#include "openvic-simulation/map/State.hpp"
#include "openvic-simulation/utility/Logger.hpp"

using namespace OpenVic;

using result_t = std::optional<bool>;

static bool equals_ignoring_case(std::string_view lhs, std::string_view rhs) {
	return std::ranges::equal(lhs, rhs, [](const char a, const char b) -> bool {
		const auto to_lower = [](const char c) -> char {
			return 'A' <= c && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
		};
		return to_lower(a) == to_lower(b);
	});
}

// The functions below return std::nullopt if the condition's value isn't of the requested kind

static std::optional<fixed_point_t> get_number(ConditionNode const& node) {
	if (ConditionNode::real_t const* real = std::get_if<ConditionNode::real_t>(&node.get_value())) {
		return *real;
	}
	if (ConditionNode::integer_t const* integer = std::get_if<ConditionNode::integer_t>(&node.get_value())) {
		return fixed_point_t(static_cast<int32_t>(*integer));
	}
	return std::nullopt;
}

static std::optional<bool> get_boolean(ConditionNode const& node) {
	if (ConditionNode::boolean_t const* boolean = std::get_if<ConditionNode::boolean_t>(&node.get_value())) {
		return *boolean;
	}
	// Conditions which accept both identifiers and booleans store "yes" and "no" as text
	if (ConditionNode::string_t const* string = std::get_if<ConditionNode::string_t>(&node.get_value())) {
		if (equals_ignoring_case(*string, "yes")) {
			return true;
		}
		if (equals_ignoring_case(*string, "no")) {
			return false;
		}
	}
	return std::nullopt;
}

static std::string_view get_string(ConditionNode const& node) {
	ConditionNode::string_t const* string = std::get_if<ConditionNode::string_t>(&node.get_value());
	return string != nullptr ? std::string_view { *string } : std::string_view {};
}

static result_t is_boolean(ConditionNode const& node, const bool actual) {
	const std::optional<bool> expected = get_boolean(node);
	return expected.has_value() ? result_t { actual == *expected } : std::nullopt;
}

// Numbers in conditions are minimums
static result_t is_at_least(ConditionNode const& node, const fixed_point_t actual) {
	const std::optional<fixed_point_t> minimum = get_number(node);
	return minimum.has_value() ? result_t { actual >= *minimum } : std::nullopt;
}

static result_t is_count_at_least(ConditionNode const& node, const size_t actual) {
	return is_at_least(node, fixed_point_t(static_cast<int32_t>(actual)));
}

static result_t is_item(ConditionNode const& node, HasIdentifier const* actual) {
	HasIdentifier const* expected = node.get_condition_value_item();
	return expected != nullptr ? result_t { actual == expected } : std::nullopt;
}

static result_t is_any_of(auto&& range, auto&& evaluate_element) {
	bool has_unknown = false;
	for (auto&& element : range) {
		const result_t result = evaluate_element(element);
		if (result.value_or(false)) {
			return true;
		}
		has_unknown |= !result.has_value();
	}
	return has_unknown ? std::nullopt : result_t { false };
}

static result_t negate(const result_t result) {
	return result.has_value() ? result_t { !*result } : std::nullopt;
}

ConditionEvaluator::ConditionEvaluator(
	InstanceManager& new_instance_manager,
	condition_scope_t const& new_this_scope,
	condition_scope_t const& new_from_scope,
	unsupported_conditions_t* new_unsupported_conditions
) : instance_manager { new_instance_manager },
	this_scope { new_this_scope },
	from_scope { new_from_scope },
	unsupported_conditions { new_unsupported_conditions } {}

std::optional<bool> ConditionEvaluator::evaluate(ConditionScript const& script) const {
	return evaluate(script.get_condition_root(), this_scope);
}

std::optional<bool> ConditionEvaluator::evaluate(ConditionNode const& node, condition_scope_t const& scope) const {
	Condition const* condition = node.get_condition();
	if (condition == nullptr) {
		return std::nullopt; // Never parsed
	}

	// Groups are only unknown because of something inside them, which has already been reported
	const std::string_view identifier = condition->get_identifier();
	const bool is_group = std::holds_alternative<ConditionNode::condition_list_t>(node.get_value());
	const result_t result = is_group ? evaluate_group(node, identifier, scope) : evaluate_supported(node, scope);

	if (!is_group && !result.has_value() && unsupported_conditions != nullptr) {
		if (unsupported_conditions->emplace(identifier).second) {
			spdlog::warn_s("The condition \"{}\" can't be evaluated yet, scripts depending on it have no effect", identifier);
		}
	}
	return result;
}

std::optional<bool> ConditionEvaluator::evaluate_all(ConditionNode const& group, condition_scope_t const& scope) const {
	return negate(is_any_of(
		std::get<ConditionNode::condition_list_t>(group.get_value()), [this, &scope](ConditionNode const& child) -> result_t {
			return negate(evaluate(child, scope));
		}
	));
}

std::optional<bool> ConditionEvaluator::evaluate_any(ConditionNode const& group, condition_scope_t const& scope) const {
	return is_any_of(
		std::get<ConditionNode::condition_list_t>(group.get_value()), [this, &scope](ConditionNode const& child) -> result_t {
			return evaluate(child, scope);
		}
	);
}

std::optional<bool> ConditionEvaluator::evaluate_supported(
	ConditionNode const& node, condition_scope_t const& scope
) const {
	const std::string_view identifier = node.get_condition()->get_identifier();

	// These don't depend on the scope
	if (identifier == "always") {
		return get_boolean(node);
	}
	if (identifier == "year") {
		return is_at_least(node, fixed_point_t(static_cast<int32_t>(instance_manager.get_today().get_year())));
	}
	if (identifier == "month") {
		// Counted from 0 in scripts
		return is_at_least(node, fixed_point_t(static_cast<int32_t>(instance_manager.get_today().get_month()) - 1));
	}
	if (identifier == "has_global_flag") {
		return instance_manager.get_global_flags().has_flag(get_string(node));
	}
	if (identifier == "great_wars_enabled") {
		return is_boolean(node, instance_manager.get_politics_instance_manager().get_great_wars_enabled());
	}
	if (identifier == "world_wars_enabled") {
		return is_boolean(node, instance_manager.get_politics_instance_manager().get_world_wars_enabled());
	}

	if (scope.country != nullptr) {
		return evaluate_country(node, identifier, *scope.country);
	}
	if (scope.province != nullptr) {
		return evaluate_province(node, identifier, *scope.province);
	}
	if (scope.state != nullptr && identifier == "is_colonial") {
		return is_boolean(node, scope.state->is_colonial_state());
	}
	return std::nullopt;
}

std::optional<bool> ConditionEvaluator::evaluate_group(
	ConditionNode const& node, std::string_view identifier, condition_scope_t const& scope
) const {
	if (identifier == "AND") {
		return evaluate_all(node, scope);
	}
	if (identifier == "OR") {
		return evaluate_any(node, scope);
	}
	if (identifier == "NOT") {
		return negate(evaluate_any(node, scope));
	}
	if (identifier == "THIS") {
		return evaluate_all(node, this_scope);
	}
	if (identifier == "FROM") {
		return evaluate_all(node, from_scope);
	}

	const auto in_country = [this, &node](CountryInstance* country) -> result_t {
		return country != nullptr ? evaluate_all(node, { .country = country }) : result_t { false };
	};
	const auto in_province = [this, &node](ProvinceInstance* province) -> result_t {
		return province != nullptr ? evaluate_all(node, { .province = province }) : result_t { false };
	};
	const auto in_state = [this, &node](State* state) -> result_t {
		return state != nullptr ? evaluate_all(node, { .state = state }) : result_t { false };
	};

	// Scopes named after a country or a province
	if (HasIdentifier const* key_item = node.get_condition_key_item()) {
		using enum identifier_type_t;
		if (node.get_condition()->key_identifier_type == COUNTRY_TAG) {
			return in_country(&instance_manager.get_country_instance_manager().get_country_instance_by_definition(
				*static_cast<CountryDefinition const*>(key_item)
			));
		}
		if (node.get_condition()->key_identifier_type == PROVINCE_ID) {
			return in_province(&instance_manager.get_map_instance().get_province_instance_by_definition(
				*static_cast<ProvinceDefinition const*>(key_item)
			));
		}
		return std::nullopt;
	}

	if (CountryInstance* country = scope.country) {
		if (identifier == "capital_scope") {
			return in_province(country->get_capital());
		}
		if (identifier == "any_owned_province") {
			return is_any_of(country->get_owned_provinces(), in_province);
		}
		if (identifier == "any_core") {
			return is_any_of(country->get_core_provinces(), in_province);
		}
		if (identifier == "any_state") {
			return is_any_of(country->get_states(), in_state);
		}
		if (identifier == "any_neighbor_country") {
			return is_any_of(country->get_neighbouring_countries(), in_country);
		}
		if (identifier == "any_greater_power") {
			return is_any_of(
				instance_manager.get_country_instance_manager().get_great_powers(),
				[&in_country](CountryInstance& great_power) -> result_t {
					return in_country(&great_power);
				}
			);
		}
	} else if (ProvinceInstance* province = scope.province) {
		if (identifier == "owner") {
			return in_country(province->get_owner());
		}
		if (identifier == "controller") {
			return in_country(province->get_controller());
		}
		if (identifier == "state_scope") {
			return in_state(province->get_state());
		}
	} else if (State* state = scope.state) {
		if (identifier == "owner") {
			return in_country(state->get_owner());
		}
	}

	return std::nullopt;
}

CountryInstance* ConditionEvaluator::get_value_country(ConditionNode const& node) const {
	if (HasIdentifier const* item = node.get_condition_value_item()) {
		return &instance_manager.get_country_instance_manager().get_country_instance_by_definition(
			*static_cast<CountryDefinition const*>(item)
		);
	}
	const std::string_view name = get_string(node);
	if (equals_ignoring_case(name, "THIS")) {
		return this_scope.country;
	}
	if (equals_ignoring_case(name, "FROM")) {
		return from_scope.country;
	}
	return nullptr;
}

// Conditions named after something the country can have, for example a technology
std::optional<bool> ConditionEvaluator::evaluate_country_key_item(
	ConditionNode const& node, CountryInstance& country
) const {
	HasIdentifier const* key_item = node.get_condition_key_item();

	switch (node.get_condition()->key_identifier_type) {
		using enum identifier_type_t;
	case TECHNOLOGY:
		return is_boolean(node, country.is_technology_unlocked(*static_cast<Technology const*>(key_item)));
	case REFORM_GROUP:
		return is_item(node, country.get_reforms().at(*static_cast<ReformGroup const*>(key_item)));
	case POP_TYPE: {
		// The proportion of the population
		const pop_sum_t total_population = country.get_total_population();
		if (total_population <= 0) {
			return false;
		}
		return is_at_least(node, fp::from_fraction(
			country.get_population_by_type()[static_cast<PopType const*>(key_item)->index], total_population
		));
	}
	case TRADE_GOOD: {
		GoodInstance const& good = instance_manager.get_good_instance_manager().get_good_instance_by_definition(
			*static_cast<GoodDefinition const*>(key_item)
		);
		return is_at_least(node, country.get_goods_data().at(good).stockpile_amount);
	}
	default:
		return std::nullopt;
	}
}

std::optional<bool> ConditionEvaluator::evaluate_country(
	ConditionNode const& node, std::string_view identifier, CountryInstance& country
) const {
	if (node.get_condition_key_item() != nullptr) {
		return evaluate_country_key_item(node, country);
	}

	using evaluate_func_t = result_t (*)(ConditionEvaluator const&, ConditionNode const&, CountryInstance&);

	static constexpr evaluate_func_t has_party_policy = [](
		ConditionEvaluator const&, ConditionNode const& node, CountryInstance& country
	) -> result_t {
		HasIdentifier const* expected = node.get_condition_value_item();
		if (expected == nullptr) {
			return std::nullopt;
		}
		CountryParty const* party = country.get_ruling_party_untracked();
		return party != nullptr && std::ranges::any_of(
			party->get_policies(), [expected](PartyPolicy const* policy) -> bool { return policy == expected; }
		);
	};

	#define COUNTRY_CONDITION(name, ...) \
		{ name, []([[maybe_unused]] ConditionEvaluator const& evaluator, ConditionNode const& node, CountryInstance& country) \
			-> result_t { __VA_ARGS__ } }

	static const string_map_t<evaluate_func_t> conditions {
		/* Status */
		COUNTRY_CONDITION("ai", return is_boolean(node, country.is_ai());),
		COUNTRY_CONDITION("civilized", return is_boolean(node, country.is_civilised());),
		COUNTRY_CONDITION("civilization_progress", return is_at_least(node, country.get_civilisation_progress());),
		COUNTRY_CONDITION("is_greater_power", return is_boolean(node, country.is_great_power());),
		COUNTRY_CONDITION("is_secondary_power", return is_boolean(node, country.is_secondary_power());),
		COUNTRY_CONDITION("colonial_nation", return is_boolean(node, country.get_owns_colonial_province());),
		COUNTRY_CONDITION("rank",
			// Lower ranks are better, so this one is a maximum
			const std::optional<fixed_point_t> rank = get_number(node);
			return rank.has_value()
				? result_t { fixed_point_t(static_cast<int32_t>(country.get_total_rank())) <= *rank }
				: std::nullopt;
		),
		COUNTRY_CONDITION("prestige", return is_at_least(node, country.get_prestige_untracked());),
		COUNTRY_CONDITION("industrial_score",
			CountryInstance const* other = evaluator.get_value_country(node);
			return other != nullptr
				? result_t { country.get_industrial_power_untracked() >= other->get_industrial_power_untracked() }
				: is_at_least(node, country.get_industrial_power_untracked());
		),
		COUNTRY_CONDITION("military_score",
			CountryInstance* other = evaluator.get_value_country(node);
			return other != nullptr
				? result_t { country.military_power.get_untracked() >= other->military_power.get_untracked() }
				: is_at_least(node, country.military_power.get_untracked());
		),
		COUNTRY_CONDITION("tag",
			CountryInstance const* other = evaluator.get_value_country(node);
			return other != nullptr ? result_t { &country == other } : std::nullopt;
		),
		COUNTRY_CONDITION("exists",
			CountryInstance const* other = evaluator.get_value_country(node);
			return other != nullptr ? result_t { other->exists() } : is_boolean(node, country.exists());
		),
		COUNTRY_CONDITION("has_country_flag", return country.has_flag(get_string(node));),
		COUNTRY_CONDITION("has_country_modifier",
			HasIdentifier const* expected = node.get_condition_value_item();
			if (expected == nullptr) {
				return std::nullopt;
			}
			return std::ranges::any_of(country.get_event_modifiers(), [expected](ModifierInstance const& modifier) -> bool {
				return modifier.get_modifier() == expected;
			});
		),

		/* Technology */
		COUNTRY_CONDITION("invention",
			HasIdentifier const* invention = node.get_condition_value_item();
			return invention != nullptr
				? result_t { country.is_invention_unlocked(*static_cast<Invention const*>(invention)) }
				: std::nullopt;
		),
		COUNTRY_CONDITION("tech_school", return is_item(node, country.get_tech_school_untracked());),

		/* Politics */
		COUNTRY_CONDITION("nationalvalue", return is_item(node, country.get_national_value_untracked());),
		COUNTRY_CONDITION("government", return is_item(node, country.get_government_type_untracked());),
		COUNTRY_CONDITION("ruling_party_ideology",
			CountryParty const* party = country.get_ruling_party_untracked();
			return is_item(node, party != nullptr ? party->ideology : nullptr);
		),
		{ "citizenship_policy", has_party_policy },
		{ "economic_policy", has_party_policy },
		{ "religious_policy", has_party_policy },
		{ "trade_policy", has_party_policy },
		{ "war_policy", has_party_policy },
		COUNTRY_CONDITION("plurality", return is_at_least(node, country.get_plurality_untracked());),
		COUNTRY_CONDITION("revanchism", return is_at_least(node, country.get_revanchism_untracked());),

		/* Population */
		COUNTRY_CONDITION("literacy", return is_at_least(node, country.get_average_literacy());),
		COUNTRY_CONDITION("average_consciousness", return is_at_least(node, country.get_average_consciousness());),
		COUNTRY_CONDITION("average_militancy", return is_at_least(node, country.get_average_militancy());),
		COUNTRY_CONDITION("primary_culture", return is_item(node, country.get_primary_culture());),
		COUNTRY_CONDITION("accepted_culture",
			HasIdentifier const* culture = node.get_condition_value_item();
			return culture != nullptr
				? result_t { country.is_accepted_culture(*static_cast<Culture const*>(culture)) }
				: std::nullopt;
		),
		COUNTRY_CONDITION("religion", return is_item(node, country.get_religion());),

		/* Budget, sliders are proportions */
		COUNTRY_CONDITION("administration_spending",
			return is_at_least(node, country.get_administration_spending_slider_value().get_value_untracked());
		),
		COUNTRY_CONDITION("education_spending",
			return is_at_least(node, country.get_education_spending_slider_value().get_value_untracked());
		),
		COUNTRY_CONDITION("military_spending",
			return is_at_least(node, country.get_military_spending_slider_value().get_value_untracked());
		),
		COUNTRY_CONDITION("social_spending",
			return is_at_least(node, country.get_social_spending_slider_value().get_value_untracked());
		),
		COUNTRY_CONDITION("money", return is_at_least(node, country.get_cash_stockpile());),
		COUNTRY_CONDITION("treasury", return is_at_least(node, country.get_cash_stockpile());),

		/* Territory */
		COUNTRY_CONDITION("num_of_cities", return is_count_at_least(node, country.get_owned_provinces().size());),
		COUNTRY_CONDITION("num_of_ports", return is_count_at_least(node, country.get_port_count());),
		COUNTRY_CONDITION("total_num_of_ports", return is_count_at_least(node, country.get_port_count());),
		COUNTRY_CONDITION("number_of_states", return is_count_at_least(node, country.get_states().size());),
		COUNTRY_CONDITION("capital",
			ProvinceInstance const* capital = country.get_capital();
			return is_item(node, capital != nullptr ? &capital->province_definition : nullptr);
		),
		COUNTRY_CONDITION("owns",
			HasIdentifier const* province = node.get_condition_value_item();
			return province != nullptr
				? result_t { evaluator.instance_manager.get_map_instance().get_province_instance_by_definition(
					*static_cast<ProvinceDefinition const*>(province)
				).get_owner() == &country }
				: std::nullopt;
		),
		COUNTRY_CONDITION("controls",
			HasIdentifier const* province = node.get_condition_value_item();
			return province != nullptr
				? result_t { evaluator.instance_manager.get_map_instance().get_province_instance_by_definition(
					*static_cast<ProvinceDefinition const*>(province)
				).get_controller() == &country }
				: std::nullopt;
		),
		COUNTRY_CONDITION("continent",
			ProvinceInstance const* capital = country.get_capital();
			return is_item(node, capital != nullptr ? capital->province_definition.get_continent() : nullptr);
		),
		COUNTRY_CONDITION("produces",
			HasIdentifier const* good = node.get_condition_value_item();
			if (good == nullptr) {
				return std::nullopt;
			}
			return std::ranges::any_of(country.get_owned_provinces(), [good](ProvinceInstance const* province) -> bool {
				return province->get_rgo_good() == good;
			});
		),
		COUNTRY_CONDITION("neighbour",
			CountryInstance const* other = evaluator.get_value_country(node);
			return other != nullptr ? result_t { country.is_neighbour(*other) } : std::nullopt;
		),

		/* War */
		COUNTRY_CONDITION("war", return is_boolean(node, country.is_at_war());),
		COUNTRY_CONDITION("war_with",
			CountryInstance const* other = evaluator.get_value_country(node);
			return other != nullptr ? result_t { country.is_at_war_with(*other) } : std::nullopt;
		),
		COUNTRY_CONDITION("alliance_with",
			CountryInstance const* other = evaluator.get_value_country(node);
			return other != nullptr ? result_t { country.has_alliance_with(*other) } : std::nullopt;
		),
		COUNTRY_CONDITION("war_exhaustion", return is_at_least(node, country.get_war_exhaustion());),
		COUNTRY_CONDITION("is_mobilised", return is_boolean(node, country.is_mobilised());),
		COUNTRY_CONDITION("is_disarmed", return is_boolean(node, country.is_disarmed());),
		COUNTRY_CONDITION("total_amount_of_divisions", return is_count_at_least(node, country.get_regiment_count());),
		COUNTRY_CONDITION("total_amount_of_ships", return is_count_at_least(node, country.get_ship_count());)
	};

	#undef COUNTRY_CONDITION

	const auto it = conditions.find(identifier);
	return it != conditions.end() ? it.value()(*this, node, country) : std::nullopt;
}

std::optional<bool> ConditionEvaluator::evaluate_province(
	ConditionNode const& node, std::string_view identifier, ProvinceInstance& province
) const {
	ProvinceDefinition const& definition = province.province_definition;

	if (identifier == "continent") {
		return is_item(node, definition.get_continent());
	}
	if (identifier == "region") {
		return is_item(node, definition.get_region());
	}
	if (identifier == "province_id") {
		return is_item(node, &definition);
	}
	if (identifier == "terrain") {
		return is_item(node, province.get_terrain_type());
	}
	if (identifier == "trade_goods") {
		return is_item(node, province.get_rgo_good());
	}
	if (identifier == "is_coastal") {
		return is_boolean(node, definition.is_coastal());
	}
	if (identifier == "port") {
		return is_boolean(node, definition.has_port());
	}
	if (identifier == "is_overseas") {
		return is_boolean(node, province.get_is_overseas());
	}
	if (identifier == "is_capital") {
		return is_boolean(node, province.get_owner() != nullptr && province.get_owner()->get_capital() == &province);
	}
	if (identifier == "is_colonial") {
		return is_boolean(node, is_colonial(province.get_colony_status()));
	}
	if (identifier == "life_rating") {
		return is_at_least(node, fixed_point_t(static_cast<int32_t>(type_safe::get(province.get_life_rating()))));
	}
	if (identifier == "literacy") {
		return is_at_least(node, province.get_average_literacy());
	}
	if (identifier == "average_consciousness") {
		return is_at_least(node, province.get_average_consciousness());
	}
	if (identifier == "average_militancy") {
		return is_at_least(node, province.get_average_militancy());
	}
	if (identifier == "owned_by") {
		CountryInstance const* owner = get_value_country(node);
		return owner != nullptr ? result_t { province.get_owner() == owner } : std::nullopt;
	}
	if (identifier == "controlled_by") {
		CountryInstance const* controller = get_value_country(node);
		return controller != nullptr ? result_t { province.get_controller() == controller } : std::nullopt;
	}
	return std::nullopt;
}
