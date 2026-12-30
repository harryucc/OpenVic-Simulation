#include "CountryAI.hpp"

#include <algorithm>

#include "openvic-simulation/core/memory/Vector.hpp"
#include "openvic-simulation/core/random/RandomGenerator.hpp"
#include "openvic-simulation/core/random/WeightedSampling.hpp"
#include "openvic-simulation/country/CountryInstance.hpp"
#include "openvic-simulation/DefinitionManager.hpp"
#include "openvic-simulation/economy/BuildingType.hpp"
#include "openvic-simulation/economy/PrivateInvestment.hpp"
#include "openvic-simulation/economy/trading/MarketInstance.hpp"
#include "openvic-simulation/InstanceManager.hpp"
#include "openvic-simulation/map/ProvinceInstance.hpp"
#include "openvic-simulation/map/State.hpp"
#include "openvic-simulation/misc/GameAction.hpp"
#include "openvic-simulation/scripts/ConditionEvaluator.hpp"
#include "openvic-simulation/utility/Logger.hpp"

using namespace OpenVic;

static constexpr fixed_point_t percent(const int32_t value) {
	return fixed_point_t(value) / 100;
}

static constexpr fixed_point_t interpolate(const fixed_point_t from, const fixed_point_t to, const fixed_point_t proportion) {
	return from + (to - from) * proportion;
}

// The same country on the same day always gets the same random values, so games stay reproducible.
static RandomU32 make_generator(const country_index_t country_index, const Date today) {
	return RandomU32 {
		(static_cast<std::uint64_t>(type_safe::get(country_index)) << 32)
			^ static_cast<std::uint64_t>((today - Date {}).to_int())
	};
}

ai_personality_t ai_personality_t::generate(const std::uint64_t seed) {
	RandomU32 generator { seed };
	const auto next_trait = [&generator]() -> fixed_point_t {
		return percent(static_cast<int32_t>(generator() % 101));
	};
	ai_personality_t personality;
	personality.ambition = next_trait();
	personality.militarism = next_trait();
	personality.curiosity = next_trait();
	personality.compassion = next_trait();
	personality.thrift = next_trait();
	return personality;
}

void CountryAIState::set_goal(const ai_goal_t new_goal, const Date today) {
	goal = new_goal;
	next_goal_choice = today + Timespan { GOAL_DURATION_DAYS };
}

std::array<fixed_point_t, AI_GOAL_COUNT> OpenVic::calculate_ai_goal_weights(
	ai_personality_t const& personality, ai_situation_t const& situation
) {
	std::array<fixed_point_t, AI_GOAL_COUNT> weights {};
	const auto weight = [&weights](const ai_goal_t goal) -> fixed_point_t& {
		return weights[static_cast<std::size_t>(goal)];
	};

	using enum ai_goal_t;
	weight(BALANCED) = percent(30);
	weight(INDUSTRY) = percent(40) + personality.ambition * 2;
	weight(MILITARY) = percent(20) + personality.militarism * 2;
	weight(LEARNING) = percent(20) + personality.curiosity * 2 + (1 - situation.literacy) / 2;
	weight(WELFARE) = percent(10) + personality.compassion * 2;
	weight(SAVINGS) = percent(10) + personality.thrift + situation.austerity * 4;

	if (situation.is_at_war) {
		weight(MILITARY) += 4;
	} else if (situation.strongest_neighbour_military_power * 2 > situation.military_power * 3) {
		weight(MILITARY) += 1;
	}

	// Finishing what was started looks more like a plan than changing direction every time
	weight(situation.current_goal) *= percent(150);

	return weights;
}

ai_goal_t OpenVic::choose_ai_goal(
	ai_personality_t const& personality, ai_situation_t const& situation, const std::uint32_t random_value
) {
	const std::array<fixed_point_t, AI_GOAL_COUNT> weights = calculate_ai_goal_weights(personality, situation);
	fixed_point_t weights_sum = 0;
	for (const fixed_point_t weight : weights) {
		weights_sum += weight;
	}
	return AI_GOALS[sample_weighted_index(random_value, weights, weights_sum)];
}

fixed_point_t OpenVic::calculate_ai_austerity(const fixed_point_t current_austerity, ai_finances_t const& finances) {
	static constexpr int32_t WORRYING_DAYS_OF_CASH = 180;
	static constexpr int32_t COMFORTABLE_DAYS_OF_CASH = 720;

	fixed_point_t change = 0;
	if (finances.was_spending_cut || finances.cash + finances.average_daily_balance * WORRYING_DAYS_OF_CASH < 0) {
		change = percent(15);
	} else if (
		finances.cash > finances.daily_spending * 30
		&& finances.cash + finances.average_daily_balance * COMFORTABLE_DAYS_OF_CASH > 0
	) {
		change = -percent(5);
	}
	return std::clamp(current_austerity + change, fixed_point_t::_0, fixed_point_t::_1);
}

fixed_point_t OpenVic::calculate_ai_construction_budget(
	ai_finances_t const& finances, const fixed_point_t outstanding_construction_cost
) {
	static constexpr int32_t DAYS_OF_SPENDING_TO_KEEP = 60;

	return std::max(
		finances.cash - finances.daily_spending * DAYS_OF_SPENDING_TO_KEEP - outstanding_construction_cost, fixed_point_t::_0
	);
}

ai_budget_t OpenVic::calculate_ai_budget(const ai_goal_t goal, const fixed_point_t austerity, const bool is_at_war) {
	static constexpr auto make_budget = [](
		const int32_t tax, const int32_t education, const int32_t administration, const int32_t military, const int32_t social
	) -> ai_budget_t {
		return { percent(tax), percent(education), percent(administration), percent(military), percent(social) };
	};

	const ai_budget_t relaxed = [goal]() -> ai_budget_t {
		switch (goal) {
			using enum ai_goal_t;
		case INDUSTRY: return make_budget(30, 70, 70, 40, 30);
		case MILITARY: return make_budget(60, 50, 60, 100, 30);
		case LEARNING: return make_budget(50, 100, 80, 40, 40);
		case WELFARE:  return make_budget(30, 80, 70, 40, 100);
		case SAVINGS:  return make_budget(70, 50, 60, 40, 20);
		case BALANCED: break;
		}
		return make_budget(50, 70, 70, 60, 50);
	}();
	const ai_budget_t austere = make_budget(100, 30, 50, 20, 0);

	ai_budget_t budget {
		interpolate(relaxed.tax, austere.tax, austerity),
		interpolate(relaxed.education, austere.education, austerity),
		interpolate(relaxed.administration, austere.administration, austerity),
		interpolate(relaxed.military, austere.military, austerity),
		interpolate(relaxed.social, austere.social, austerity)
	};
	if (is_at_war) {
		budget.military = std::max(budget.military, percent(80));
	}
	return budget;
}

fixed_point_t OpenVic::calculate_ai_technology_weight(
	const ai_goal_t goal, std::string_view folder_identifier, const fixed_point_t base_weight
) {
	// Mods may leave the weight out, or use very large values which could overflow when summed and sampled
	const fixed_point_t weight = base_weight > 0 ? std::min(base_weight, fixed_point_t(20)) : fixed_point_t::_1;

	const bool is_favoured = [goal, folder_identifier]() -> bool {
		switch (goal) {
			using enum ai_goal_t;
		case INDUSTRY: return folder_identifier.starts_with("industry") || folder_identifier.starts_with("commerce");
		case MILITARY: return folder_identifier.starts_with("army") || folder_identifier.starts_with("navy");
		case LEARNING:
		case WELFARE:  return folder_identifier.starts_with("culture");
		case SAVINGS:  return folder_identifier.starts_with("commerce");
		case BALANCED: break;
		}
		return false;
	}();
	return is_favoured ? weight * 5 : weight;
}

CountryAIManager::CountryAIManager(InstanceManager& new_instance_manager, GameActionManager const& new_game_action_manager)
	: instance_manager { new_instance_manager }, game_action_manager { new_game_action_manager } {}

void CountryAIManager::update_goal(CountryInstance& country) {
	CountryAIState const& state = country.get_ai_state();

	fixed_point_t strongest_neighbour_military_power = 0;
	for (CountryInstance* neighbour : country.get_neighbouring_countries()) {
		strongest_neighbour_military_power = std::max(
			strongest_neighbour_military_power, neighbour->military_power.get_untracked()
		);
	}

	const ai_situation_t situation {
		.current_goal = state.goal,
		.austerity = state.austerity,
		.literacy = country.get_average_literacy(),
		.military_power = country.military_power.get_untracked(),
		.strongest_neighbour_military_power = strongest_neighbour_military_power,
		.is_at_war = country.is_at_war()
	};

	RandomU32 generator = make_generator(country.index, instance_manager.get_today());
	const ai_goal_t goal = choose_ai_goal(state.personality, situation, generator());

	if (country.is_great_power()) {
		SPDLOG_INFO("AI: great power {} chose the goal {}", country, get_ai_goal_identifier(goal));
	}
	game_action_manager.execute_game_action(set_ai_goal_argument_t { country.index, goal });
}

void CountryAIManager::update_budget(CountryInstance& country) const {
	CountryAIState const& state = country.get_ai_state();
	const ai_budget_t budget = calculate_ai_budget(state.goal, state.austerity, country.is_at_war());

	const auto position_in_range = [](
		ReadOnlyClampedValue const& slider, const fixed_point_t proportion
	) -> fixed_point_t {
		return interpolate(slider.get_min(), slider.get_max(), proportion);
	};
	const country_index_t index = country.index;

	for (auto const& [strata, slider] : country.get_tax_rate_slider_value_by_strata()) {
		game_action_manager.execute_game_action(
			set_strata_tax_argument_t { index, strata.index, position_in_range(slider, budget.tax) }
		);
	}
	game_action_manager.execute_game_action(set_education_spending_argument_t {
		index, position_in_range(country.get_education_spending_slider_value(), budget.education)
	});
	game_action_manager.execute_game_action(set_administration_spending_argument_t {
		index, position_in_range(country.get_administration_spending_slider_value(), budget.administration)
	});
	game_action_manager.execute_game_action(set_military_spending_argument_t {
		index, position_in_range(country.get_military_spending_slider_value(), budget.military)
	});
	game_action_manager.execute_game_action(set_social_spending_argument_t {
		index, position_in_range(country.get_social_spending_slider_value(), budget.social)
	});
	// Trade freely unless money is needed, the slider's own limits decide what is possible
	game_action_manager.execute_game_action(set_tariff_rate_argument_t {
		index, country.get_tariff_rate_slider_value().get_max() * state.austerity
	});
}

void CountryAIManager::update_research(CountryInstance& country) const {
	const Date today = instance_manager.get_today();
	CountryAIState& state = country.get_ai_state();

	if (country.get_current_research_untracked() != nullptr || !country.is_civilised() || today < state.next_research_choice) {
		return;
	}

	const ConditionEvaluator evaluator { instance_manager, condition_scope_t::from_country(country) };
	memory::vector<Technology const*> technologies;
	memory::vector<fixed_point_t> weights;
	fixed_point_t weights_sum = 0;
	for (
		Technology const& technology :
		instance_manager.definition_manager.get_research_manager().get_technology_manager().get_technologies()
	) {
		if (!country.can_research_tech(technology, today)) {
			continue;
		}
		// Unlikely technologies keep a small chance, so that there is always something to choose
		ConditionalWeightFactorMul const& ai_chance = technology.get_ai_chance();
		const fixed_point_t base_weight = ai_chance.get_base() > 0
			? std::max(evaluator.evaluate_weight(ai_chance), percent(1))
			: fixed_point_t::_0;
		const fixed_point_t weight = calculate_ai_technology_weight(
			state.goal, technology.area.folder.get_identifier(), base_weight
		);
		technologies.push_back(&technology);
		weights.push_back(weight);
		weights_sum += weight;
	}

	if (technologies.empty()) {
		// More technologies only become available with time, so don't search through them every day
		state.next_research_choice = today + Timespan { 30 };
		return;
	}

	RandomU32 generator = make_generator(country.index, today);
	Technology const& technology = *technologies[sample_weighted_index(generator(), weights, weights_sum)];
	game_action_manager.execute_game_action(start_research_argument_t { country.index, technology.index });
}

void CountryAIManager::update_construction(CountryInstance& country) const {
	CountryAIState const& state = country.get_ai_state();
	if (state.austerity > fixed_point_t::_0_50) {
		return;
	}

	DefinitionManager const& definition_manager = instance_manager.definition_manager;
	ModifierEffectCache const& modifier_effect_cache = definition_manager.get_modifier_manager().get_modifier_effect_cache();

	// Keep enough to run the country for a while, what is left can be spent on something new
	const fixed_point_t spare_cash = calculate_ai_construction_budget({
		.cash = country.get_cash_stockpile(),
		.daily_spending = country.projected_spending.get_untracked()
	}, country.get_outstanding_construction_cost());

	const bool wants_factories = state.goal == ai_goal_t::INDUSTRY || state.goal == ai_goal_t::BALANCED;
	if (wants_factories && try_build_factory(country, spare_cash)) {
		return;
	}

	MarketInstance const& market_instance = instance_manager.get_market_instance();
	const auto can_afford = [&country, &market_instance, spare_cash](BuildingInstance const& building) -> bool {
		const fixed_point_map_t<GoodDefinition const*> goods = country.get_construction_goods_cost(building.building_type);
		for (auto const& [good, quantity] : goods) {
			if (!market_instance.get_is_available(good->index)) {
				return false;
			}
		}
		return country.get_market_value(goods)
			+ building.building_type.get_money_cost(building.get_level() + building_level_t(1)) <= spare_cash;
	};

	ProvinceInstance* best_province = nullptr;
	BuildingType const* best_building_type = nullptr;
	int64_t best_score = -1;
	size_t ongoing_count = 0;

	for (ProvinceInstance* province : country.get_owned_provinces()) {
		for (BuildingInstance const& building : province->get_buildings()) {
			using enum BuildingInstance::ExpansionState;
			if (building.is_expansion_in_progress()) {
				++ongoing_count;
				continue;
			}

			BuildingType const& building_type = building.building_type;
			const bool is_wanted = state.goal == ai_goal_t::MILITARY
				? building_type.fort_level > building_level_t(0) || building_type.naval_capacity > 0
				: building_type.infrastructure > 0;

			if (
				!is_wanted || building.get_expansion_state() != CanExpand || !can_afford(building) || !building_type.can_be_built_in(
					modifier_effect_cache, building.get_level() + building_level_t(1), country, *province
				)
			) {
				continue;
			}

			// Prefer the places where the most people benefit and which have the least so far
			const int64_t score = type_safe::get(province->get_total_population())
				/ (static_cast<int64_t>(type_safe::get(building.get_level())) + 1);
			if (score > best_score) {
				best_score = score;
				best_province = province;
				best_building_type = &building_type;
			}
		}
	}

	// Starting everything at once would only make the projects compete for the same goods
	const size_t provinces_per_project = state.goal == ai_goal_t::INDUSTRY ? 10 : 30;
	const size_t max_ongoing_count = 1 + country.get_owned_provinces().size() / provinces_per_project;

	if (best_province == nullptr || ongoing_count >= max_ongoing_count) {
		return;
	}

	game_action_manager.execute_game_action(expand_province_building_argument_t {
		country.index, best_province->index, best_building_type->province_building_index.value()
	});
}

bool CountryAIManager::try_build_factory(CountryInstance& country, const fixed_point_t spare_cash) const {
	RuleSet const& rule_set = country.get_rule_set();
	if (!rule_set.may_build_factory_domestically() && !rule_set.may_expand_factory_domestically()) {
		return false;
	}

	size_t ongoing_count = 0;
	for (State const* const state : country.get_states()) {
		for (memory::unique_ptr<FactoryProducer> const& factory : state->get_factories()) {
			ongoing_count += factory->building.is_expansion_in_progress();
		}
	}
	const size_t max_ongoing_count = 1 + country.get_states().size() / 5;
	if (ongoing_count >= max_ongoing_count) {
		return false;
	}

	const std::optional<factory_project_t> project = find_best_factory_project(
		country, spare_cash, instance_manager.definition_manager.get_economy_manager().get_building_type_manager(),
		instance_manager.get_market_instance(), project_sponsor_t::GOVERNMENT
	);
	if (!project.has_value()) {
		return false;
	}

	const province_index_t province_index = project->state->get_capital()->index;
	return project->is_expansion
		? game_action_manager.execute_game_action(
			expand_factory_argument_t { country.index, province_index, project->building_type->index }
		)
		: game_action_manager.execute_game_action(
			build_factory_argument_t { country.index, province_index, project->building_type->index }
		);
}

void CountryAIManager::update_leaders(CountryInstance& country) const {
	if (country.get_create_leader_count() < 1) {
		return;
	}

	using enum unit_branch_t;
	unit_branch_t branch = INVALID_BRANCH;
	if (country.get_general_count() < country.get_army_count()) {
		branch = LAND;
	} else if (country.get_admiral_count() < country.get_navy_count()) {
		branch = NAVAL;
	} else {
		return;
	}
	game_action_manager.execute_game_action(create_leader_argument_t { country.index, branch });
}

void CountryAIManager::tick(const Date today) {
	static constexpr uint32_t DAYS_BETWEEN_UPDATES = 30;

	for (CountryInstance& country : instance_manager.get_country_instance_manager().get_country_instances()) {
		if (!country.is_ai() || !country.exists() || country.is_rebel_country()) {
			continue;
		}

		CountryAIState& state = country.get_ai_state();

		const bool needs_goal = today >= state.next_goal_choice;
		if (needs_goal) {
			update_goal(country);
		}

		// Spread the countries over the month so that no single day has to do all the work
		const bool is_update_day =
			(static_cast<uint64_t>((today - Date {}).to_int()) + type_safe::get(country.index)) % DAYS_BETWEEN_UPDATES == 0;
		if (is_update_day) {
			fixed_point_t balance_sum = 0;
			for (const fixed_point_t balance : country.get_balance_history()) {
				balance_sum += balance;
			}
			const size_t history_size = country.get_balance_history().size();

			state.austerity = calculate_ai_austerity(state.austerity, {
				.cash = country.get_cash_stockpile(),
				.average_daily_balance = history_size > 0
					? balance_sum / static_cast<int32_t>(history_size)
					: fixed_point_t::_0,
				.daily_spending = country.projected_spending.get_untracked(),
				.was_spending_cut = country.get_was_administration_budget_cut_yesterday()
					|| country.get_was_education_budget_cut_yesterday()
					|| country.get_was_military_budget_cut_yesterday()
					|| country.get_was_social_budget_cut_yesterday()
			});
			update_construction(country);
			update_leaders(country);
		}

		if (needs_goal || is_update_day) {
			update_budget(country);
		}

		update_research(country);
	}
}
