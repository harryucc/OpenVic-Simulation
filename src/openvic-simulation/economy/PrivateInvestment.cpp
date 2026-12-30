#include "PrivateInvestment.hpp"

#include <algorithm>
#include <cstdint>

#include "openvic-simulation/core/memory/Vector.hpp"
#include "openvic-simulation/core/object/FixedPoint/Math.hpp"
#include "openvic-simulation/country/CountryInstance.hpp"
#include "openvic-simulation/country/CountryInstanceManager.hpp"
#include "openvic-simulation/economy/BuildingType.hpp"
#include "openvic-simulation/economy/GoodDefinition.hpp"
#include "openvic-simulation/economy/GoodInstance.hpp"
#include "openvic-simulation/economy/production/FactoryProducer.hpp"
#include "openvic-simulation/economy/production/ProductionType.hpp"
#include "openvic-simulation/economy/trading/MarketInstance.hpp"
#include "openvic-simulation/map/ProvinceInstance.hpp"
#include "openvic-simulation/map/State.hpp"
#include "openvic-simulation/population/Pop.hpp"
#include "openvic-simulation/population/PopType.hpp"
#include "openvic-simulation/utility/Logger.hpp"

using namespace OpenVic;

static constexpr int32_t DAYS_BETWEEN_INVESTMENTS = 30;
// Capitalists keep enough to live from until the next time they invest
static constexpr int32_t DAYS_OF_NEEDS_TO_KEEP = 30;
static constexpr size_t MAX_NEW_PROJECTS = 3;
// Prices change while the goods are bought, so that the treasury usually doesn't lose money on private projects
static constexpr fixed_point_t GOODS_COST_MARGIN = fixed_point_t(11) / 10;

static bool are_goods_available(
	fixed_point_map_t<GoodDefinition const*> const& goods, MarketInstance const& market_instance
) {
	return std::all_of(goods.begin(), goods.end(), [&market_instance](auto const& good_and_quantity) -> bool {
		return market_instance.get_is_available(good_and_quantity.first->index);
	});
}

fixed_point_t OpenVic::calculate_daily_needs_cost(PopType const& pop_type, MarketInstance const& market_instance) {
	fixed_point_t cost = 0;
	for (auto const* needs : { &pop_type.get_life_needs(), &pop_type.get_everyday_needs(), &pop_type.get_luxury_needs() }) {
		for (auto const& [good_index, quantity] : *needs) {
			if (market_instance.get_is_available(good_index)) {
				cost += quantity * market_instance.get_good_instance(good_index).get_price();
			}
		}
	}
	return cost;
}

std::optional<factory_project_t> OpenVic::find_best_factory_project(
	CountryInstance& country,
	const fixed_point_t budget,
	BuildingTypeManager const& building_type_manager,
	MarketInstance const& market_instance,
	const project_sponsor_t sponsor
) {
	// Victoria 2's factories make a loss on many goods, a new one has to be worth the wait
	static constexpr fixed_point_t MIN_PROFIT_MARGIN = fixed_point_t(20) / 100;
	static constexpr fixed_point_t MIN_EMPLOYMENT_TO_EXPAND = fixed_point_t(90) / 100;

	// The factories which could be built somewhere, as looking at all of them in every state takes longer
	struct candidate_t {
		BuildingType const& building_type;
		fixed_point_t profit_margin, expansion_cost, new_cost;
	};
	memory::vector<candidate_t> candidates;
	for (BuildingType const& building_type : building_type_manager.get_building_types()) {
		if (building_type.production_type == nullptr || !country.is_building_type_unlocked(building_type)) {
			continue;
		}
		ProductionType const& production_type = *building_type.production_type;
		if (
			!are_goods_available(building_type.goods_cost, market_instance)
			|| !are_goods_available(production_type.input_goods, market_instance)
		) {
			continue;
		}
		const fixed_point_t profit_margin = FactoryProducer::estimate_profit_margin(production_type, market_instance);
		const fixed_point_t cost = country.get_market_value(country.get_construction_goods_cost(building_type));
		if (profit_margin >= MIN_PROFIT_MARGIN && cost <= budget) {
			candidates.push_back({
				building_type, profit_margin, cost,
				cost + FactoryProducer::calculate_starting_budget(production_type, market_instance)
			});
		}
	}
	if (candidates.empty()) {
		return std::nullopt;
	}

	std::optional<factory_project_t> best_project;
	fixed_point_t best_score = 0;
	for (State* const state : country.get_states()) {
		if (state->is_colonial_state()) {
			continue;
		}
		for (candidate_t const& candidate : candidates) {
			ProductionType const& production_type = *candidate.building_type.production_type;
			// There is no point in building a factory which would stay empty, or only take workers from another one
			int64_t unemployed_count = 0;
			for (Job const& job : production_type.get_jobs()) {
				unemployed_count += type_safe::get(state->get_unemployed_pops_by_type()[job.pop_type_index]);
			}
			const fixed_point_t expected_employment = std::min(
				fp::from_fraction(
					unemployed_count, static_cast<int64_t>(type_safe::get(production_type.base_workforce_size))
				),
				fixed_point_t::_1
			);
			if (expected_employment < fixed_point_t::_0_50) {
				continue;
			}

			FactoryProducer const* const factory = state->get_factory(candidate.building_type);
			const bool is_expansion = factory != nullptr;
			const fixed_point_t cost = is_expansion ? candidate.expansion_cost : candidate.new_cost;
			const fixed_point_t score = std::min(candidate.profit_margin, fixed_point_t(10)) * expected_employment;
			if (cost > budget || score <= best_score) {
				continue;
			}
			const bool is_possible = is_expansion
				? state->can_expand_factory(candidate.building_type, country, sponsor)
					&& factory->get_average_profit() > 0
					&& fp::from_fraction(factory->get_total_employee_count(), factory->get_max_employee_count())
						>= MIN_EMPLOYMENT_TO_EXPAND
				: state->can_build_factory(candidate.building_type, country, sponsor);
			if (is_possible) {
				best_score = score;
				best_project = factory_project_t { state, &candidate.building_type, is_expansion, cost };
			}
		}
	}
	return best_project;
}

namespace {
	struct investor_t {
		Pop& pop;
		fixed_point_t spare_cash;
	};

	struct railroad_project_t {
		ProvinceInstance* province;
		province_building_index_t building_index;
		fixed_point_t cost;
	};
}

static memory::vector<investor_t> find_investors(CountryInstance const& country, MarketInstance const& market_instance) {
	memory::vector<investor_t> investors;
	for (State* const state : country.get_states()) {
		for (auto const& pops : state->get_pops_cache_by_type()) {
			if (pops.empty() || !pops.front().get().get_type().can_invest) {
				continue;
			}
			const fixed_point_t cash_to_keep_per_denominator =
				calculate_daily_needs_cost(pops.front().get().get_type(), market_instance) * DAYS_OF_NEEDS_TO_KEEP;
			for (Pop& pop : pops) {
				if (pop.get_location().get_owner() != &country) {
					continue;
				}
				const fixed_point_t spare_cash = pop.get_cash().get_copy_of_value()
					- fp::mul_div(cash_to_keep_per_denominator, pop.get_size(), Pop::size_denominator);
				if (spare_cash > 0) {
					investors.push_back({ pop, spare_cash });
				}
			}
		}
	}
	return investors;
}

static std::optional<railroad_project_t> find_best_railroad_project(
	CountryInstance& country,
	const fixed_point_t budget,
	MarketInstance const& market_instance,
	ModifierEffectCache const& modifier_effect_cache
) {
	std::optional<railroad_project_t> best_project;
	int64_t best_score = 0;
	for (State* const state : country.get_states()) {
		if (state->is_colonial_state()) {
			continue;
		}
		const bool has_factories = std::any_of(
			state->get_factories().begin(), state->get_factories().end(),
			[](memory::unique_ptr<FactoryProducer> const& factory) -> bool { return factory->is_built(); }
		);
		for (ProvinceInstance& province : state->get_provinces()) {
			for (province_building_index_t index(0); index < province.get_buildings().size(); ++index) {
				BuildingInstance const& building = province.get_buildings()[index];
				BuildingType const& building_type = building.building_type;
				if (
					building_type.infrastructure <= 0
					|| building.get_expansion_state() != BuildingInstance::ExpansionState::CanExpand
				) {
					continue;
				}
				// Where the most people and goods are waiting for a train
				const int64_t score = type_safe::get(province.get_total_population()) * (has_factories ? 2 : 1)
					/ (static_cast<int64_t>(type_safe::get(building.get_level())) + 1);
				if (score <= best_score) {
					continue;
				}
				const building_level_t next_level = building.get_level() + building_level_t(1);
				if (
					!are_goods_available(building_type.goods_cost, market_instance)
					|| !building_type.can_be_built_in(
						modifier_effect_cache, next_level, country, province, project_sponsor_t::CAPITALISTS
					)
				) {
					continue;
				}
				const fixed_point_t cost = country.get_market_value(country.get_construction_goods_cost(building_type))
					+ building_type.get_money_cost(next_level);
				if (cost <= budget) {
					best_score = score;
					best_project = railroad_project_t { &province, index, cost };
				}
			}
		}
	}
	return best_project;
}

static size_t count_ongoing_private_projects(CountryInstance const& country) {
	size_t count = 0;
	const auto is_private_project = [](BuildingInstance const& building) -> bool {
		return building.is_expansion_in_progress() && building.get_sponsor() == project_sponsor_t::CAPITALISTS;
	};
	for (State const* const state : country.get_states()) {
		for (memory::unique_ptr<FactoryProducer> const& factory : state->get_factories()) {
			count += is_private_project(factory->building);
		}
	}
	for (ProvinceInstance const* const province : country.get_owned_provinces()) {
		for (BuildingInstance const& building : province->get_buildings()) {
			count += is_private_project(building);
		}
	}
	return count;
}

// Everyone pays the same part of what they can spare, and together exactly the cost
static void collect_payments(memory::vector<investor_t>& investors, fixed_point_t total_spare_cash, fixed_point_t cost) {
	for (investor_t& investor : investors) {
		if (cost <= 0 || total_spare_cash <= 0) {
			break;
		}
		const fixed_point_t payment = investor.spare_cash >= total_spare_cash
			? cost
			: std::min(cost * (investor.spare_cash / total_spare_cash), investor.spare_cash);
		total_spare_cash -= investor.spare_cash;
		if (payment > 0) {
			investor.pop.add_investments_expense(payment);
			investor.spare_cash -= payment;
			cost -= payment;
		}
	}
}

static void invest(
	CountryInstance& country,
	BuildingTypeManager const& building_type_manager,
	MarketInstance const& market_instance,
	ModifierEffectCache const& modifier_effect_cache,
	const Date today
) {
	using enum project_sponsor_t;

	memory::vector<investor_t> investors = find_investors(country, market_instance);
	if (investors.empty()) {
		return;
	}

	// Too many projects at once would only compete for the same goods
	const size_t max_ongoing_count = 1 + country.get_states().size() / 3;
	size_t ongoing_count = count_ongoing_private_projects(country);

	for (size_t started = 0; started < MAX_NEW_PROJECTS && ongoing_count < max_ongoing_count; ++started, ++ongoing_count) {
		fixed_point_t total_spare_cash = 0;
		for (investor_t const& investor : investors) {
			total_spare_cash += investor.spare_cash;
		}
		const fixed_point_t budget = total_spare_cash / GOODS_COST_MARGIN;
		const auto start = [&](const fixed_point_t cost, auto start_project) -> bool {
			const fixed_point_t payment = std::min(cost * GOODS_COST_MARGIN, total_spare_cash);
			country.add_to_cash_stockpile(payment);
			if (!start_project()) {
				country.add_to_cash_stockpile(-payment);
				return false;
			}
			collect_payments(investors, total_spare_cash, payment);
			return true;
		};

		if (
			const std::optional<factory_project_t> project =
				find_best_factory_project(country, budget, building_type_manager, market_instance, CAPITALISTS)
		) {
			if (!start(project->cost, [&]() -> bool {
				return project->is_expansion
					? project->state->expand_factory(*project->building_type, country, CAPITALISTS)
					: project->state->build_factory(*project->building_type, country, market_instance, today, CAPITALISTS);
			})) {
				return;
			}
			SPDLOG_INFO("Capitalists of {} invest {} in {} in {}", country, project->cost, *project->building_type, *project->state);
			continue;
		}

		// Don't spend it on something else when there is already half of what a good factory costs
		if (find_best_factory_project(country, budget * 2, building_type_manager, market_instance, CAPITALISTS).has_value()) {
			return;
		}

		const std::optional<railroad_project_t> project =
			find_best_railroad_project(country, budget, market_instance, modifier_effect_cache);
		if (!project.has_value() || !start(project->cost, [&]() -> bool {
			return project->province->expand_building(
				modifier_effect_cache, project->building_index, country, CAPITALISTS
			);
		})) {
			return;
		}
		SPDLOG_INFO("Capitalists of {} invest {} in infrastructure in province {}", country, project->cost, *project->province);
	}
}

// Shows whether capitalists are getting anywhere even when none of them can afford to build something yet
static void log_monthly_summary(
	CountryInstanceManager& country_instance_manager, MarketInstance const& market_instance, const Date today
) {
	int64_t people = 0;
	size_t investor_count = 0, ongoing_count = 0;
	fixed_point_t cash = 0, spare_cash = 0;
	for (CountryInstance const& country : country_instance_manager.get_country_instances()) {
		for (State const* const state : country.get_states()) {
			for (auto const& pops : state->get_pops_cache_by_type()) {
				if (pops.empty() || !pops.front().get().get_type().can_invest) {
					continue;
				}
				for (Pop const& pop : pops) {
					people += type_safe::get(pop.get_size());
					cash += pop.get_cash().get_copy_of_value();
				}
			}
		}
		for (investor_t const& investor : find_investors(country, market_instance)) {
			++investor_count;
			spare_cash += investor.spare_cash;
		}
		ongoing_count += count_ongoing_private_projects(country);
	}
	SPDLOG_INFO(
		"Capitalists worldwide on {}: {} people with {} money, {} groups can spare {}, {} projects under construction",
		today, people, cash, investor_count, spare_cash, ongoing_count
	);
}

void OpenVic::tick_private_investment(
	CountryInstanceManager& country_instance_manager,
	BuildingTypeManager const& building_type_manager,
	MarketInstance const& market_instance,
	ModifierEffectCache const& modifier_effect_cache,
	const Date today
) {
	for (CountryInstance& country : country_instance_manager.get_country_instances()) {
		// Spread the countries over the month so that no single day has to do all the work
		const int64_t offset = static_cast<int64_t>((today - Date {}).to_int()) + type_safe::get(country.index);
		if (offset % DAYS_BETWEEN_INVESTMENTS == 0 && country.exists() && !country.is_rebel_country()) {
			invest(country, building_type_manager, market_instance, modifier_effect_cache, today);
		}
	}

	if (static_cast<int64_t>((today - Date {}).to_int()) % DAYS_BETWEEN_INVESTMENTS == 0) {
		log_monthly_summary(country_instance_manager, market_instance, today);
	}
}
