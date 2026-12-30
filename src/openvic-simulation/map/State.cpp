#include "State.hpp"

#include <algorithm>
#include <span>

#include "openvic-simulation/core/error/ErrorMacros.hpp"
#include "openvic-simulation/core/object/FixedPoint.hpp"
#include "openvic-simulation/core/object/FixedPoint/Math.hpp"
#include "openvic-simulation/country/CountryInstance.hpp"
#include "openvic-simulation/economy/BuildingType.hpp"
#include "openvic-simulation/economy/production/ProductionType.hpp"
#include "openvic-simulation/economy/trading/MarketInstance.hpp"
#include "openvic-simulation/map/MapDefinition.hpp"
#include "openvic-simulation/map/MapInstance.hpp"
#include "openvic-simulation/map/ProvinceInstance.hpp"
#include "openvic-simulation/map/Region.hpp"
#include "openvic-simulation/modifier/ModifierEffectCache.hpp"
#include "openvic-simulation/politics/RuleSet.hpp"
#include "openvic-simulation/population/Pop.hpp"
#include "openvic-simulation/population/PopsAggregateDeps.hpp"
#include "openvic-simulation/population/PopType.hpp"
#include "openvic-simulation/types/ConstructorTags.hpp"

using namespace OpenVic;

State::State(
	StateSet const& new_state_set,
	ProvinceInstance* new_capital,
	memory::vector<std::reference_wrapper<ProvinceInstance>>&& new_provinces,
	colony_status_t new_colony_status,
	PopsAggregateDeps const& pops_aggregate_deps
) : PopsAggregate { pops_aggregate_deps },
	state_set { new_state_set },
	capital { new_capital },
	provinces { std::move(new_provinces) },
	colony_status { new_colony_status },
	pops_cache_by_type { generate_values, pops_aggregate_deps.pop_type_count }
{
	_update_country();
}

memory::string State::get_identifier() const {
	return memory::fmt::format(
		"{}_{}_{}",
		state_set.region,
		ovfmt::validate(get_owner(), "NoCountry"),
		ProvinceInstance::get_colony_status_string(colony_status)
	);
}

CountryInstance* State::get_owner() const {
	return capital == nullptr
		? static_cast<CountryInstance*>(nullptr)
		: capital->get_owner();
}

void State::update_gamestate(const Date today) {
	clear_pops_aggregate();

	for (memory::vector<std::reference_wrapper<Pop>>& pops_cache : pops_cache_by_type) {
		pops_cache.clear();
	}

	coastal = false;
	for (ProvinceInstance& province : provinces) {
		coastal |= province.province_definition.is_coastal();
		add_pops_aggregate(province);

		{
			pop_type_index_t pop_type_index {};
			for (auto const& province_pops_of_type : province.get_pops_cache_by_type()) {
				memory::vector<std::reference_wrapper<Pop>>& state_pops_of_type = pops_cache_by_type[pop_type_index];
				state_pops_of_type.insert(
					state_pops_of_type.end(),
					province_pops_of_type.begin(),
					province_pops_of_type.end()
				);
				++pop_type_index;
			}
		}
	}

	normalise_pops_aggregate();

	for (memory::unique_ptr<FactoryProducer> const& factory : factories) {
		factory->building.update_gamestate(today);
	}

	int32_t total_factory_levels_in_state = 0;
	int64_t potential_employment_in_state = 0; // sum of (factory level * production method base_workforce_size)
	memory::vector<pop_type_index_t> worker_types;
	for (memory::unique_ptr<FactoryProducer> const& factory : factories) {
		total_factory_levels_in_state += type_safe::get(factory->building.get_level());
		potential_employment_in_state += factory->get_max_employee_count();
		for (Job const& job : factory->production_type.get_jobs()) {
			if (std::find(worker_types.begin(), worker_types.end(), job.pop_type_index) == worker_types.end()) {
				worker_types.push_back(job.pop_type_index);
			}
		}
	}
	int64_t potential_workforce_in_state = 0; // sum of worker pops, regardless of employment
	for (const pop_type_index_t worker_type : worker_types) {
		potential_workforce_in_state += type_safe::get(get_population_by_type()[worker_type]);
	}

	fixed_point_t workforce_scalar;
	constexpr fixed_point_t min_workforce_scalar = fixed_point_t::_0_20;
	constexpr fixed_point_t max_workforce_scalar = MAX_INDUSTRIAL_POWER_PER_LEVEL;
	if (potential_employment_in_state <= 0) {
		workforce_scalar = min_workforce_scalar;
	} else {
		workforce_scalar = std::clamp(
			fp::from_fraction(potential_workforce_in_state / 100 * 400, potential_employment_in_state),
			min_workforce_scalar, max_workforce_scalar
		);
	}

	industrial_power = total_factory_levels_in_state * workforce_scalar;
	_update_country();
}

void State::_update_country() {
	CountryInstance* const owner_ptr = get_owner();
	if (owner_ptr == previous_country_ptr) { 
		return;
	}
	
	update_parties_for_votes(owner_ptr);
	if (previous_country_ptr != nullptr) {
		previous_country_ptr->remove_state(*this);
	}

	if (owner_ptr != nullptr) {
		owner_ptr->add_state(*this);
	}

	previous_country_ptr = owner_ptr;
	_cancel_factory_construction();
}

void State::_cancel_factory_construction() {
	for (memory::unique_ptr<FactoryProducer> const& factory : factories) {
		factory->cancel_construction();
	}
	std::erase_if(factories, [this](memory::unique_ptr<FactoryProducer> const& factory) -> bool {
		if (factory->is_built()) {
			return false;
		}
		if (CountryInstance* const owner_ptr = get_owner()) {
			owner_ptr->add_to_cash_stockpile(factory->take_budget());
		}
		return true;
	});
}

FactoryProducer* State::get_factory(BuildingType const& building_type) {
	for (memory::unique_ptr<FactoryProducer> const& factory : factories) {
		if (factory->building.building_type == building_type) {
			return factory.get();
		}
	}
	return nullptr;
}

FactoryProducer const* State::get_factory(BuildingType const& building_type) const {
	return const_cast<State*>(this)->get_factory(building_type);
}

bool State::can_build_factory(
	BuildingType const& building_type, CountryInstance const& actor, const project_sponsor_t sponsor
) const {
	// TODO - foreign investment
	return building_type.production_type != nullptr
		&& get_owner() == &actor
		&& !is_colonial_state()
		&& factories.size() < MAX_FACTORY_COUNT
		&& get_factory(building_type) == nullptr
		&& (sponsor == project_sponsor_t::CAPITALISTS
			? building_type.is_pop_build_factory && actor.get_rule_set().pop_may_build_factory_domestically()
			: actor.get_rule_set().may_build_factory_domestically())
		&& actor.is_building_type_unlocked(building_type)
		&& building_type.production_type->is_valid_for_factory_in(*this);
}

bool State::can_expand_factory(
	BuildingType const& building_type, CountryInstance const& actor, const project_sponsor_t sponsor
) const {
	FactoryProducer const* const factory = get_factory(building_type);
	return factory != nullptr
		&& get_owner() == &actor
		&& factory->is_built()
		&& factory->building.get_expansion_state() == BuildingInstance::ExpansionState::CanExpand
		&& (sponsor == project_sponsor_t::CAPITALISTS
			? actor.get_rule_set().pop_may_expand_factory_domestically()
			: actor.get_rule_set().may_expand_factory_domestically())
		&& actor.is_building_type_unlocked(building_type);
}

bool State::build_factory(
	BuildingType const& building_type, CountryInstance& actor, MarketInstance const& market_instance, const Date today,
	const project_sponsor_t sponsor
) {
	if (!can_build_factory(building_type, actor, sponsor)) {
		return false;
	}

	const fixed_point_t starting_budget =
		FactoryProducer::calculate_starting_budget(*building_type.production_type, market_instance);
	if (!actor.pay_construction_money(starting_budget)) {
		return false;
	}

	FactoryProducer& factory = *factories.emplace_back(
		memory::make_unique<FactoryProducer>(building_type, building_level_t(0), starting_budget)
	);
	// New buildings only know that they can be expanded after an update
	factory.building.update_gamestate(today);
	if (!factory.start_construction(actor, sponsor)) {
		actor.add_to_cash_stockpile(starting_budget);
		factories.pop_back();
		return false;
	}
	return true;
}

bool State::expand_factory(
	BuildingType const& building_type, CountryInstance& actor, const project_sponsor_t sponsor
) {
	return can_expand_factory(building_type, actor, sponsor)
		&& get_factory(building_type)->start_construction(actor, sponsor);
}

bool State::set_factory_closed(BuildingType const& building_type, CountryInstance const& actor, const bool closed) {
	FactoryProducer* const factory = get_factory(building_type);
	RuleSet const& rule_set = actor.get_rule_set();
	if (
		factory == nullptr || get_owner() != &actor || factory->is_closed() == closed
		|| !(closed ? rule_set.may_close_factory_domestically() : rule_set.may_open_factory_domestically())
	) {
		return false;
	}
	factory->set_closed(closed);
	return true;
}

bool State::set_factory_subsidised(
	BuildingType const& building_type, CountryInstance const& actor, const bool subsidised
) {
	FactoryProducer* const factory = get_factory(building_type);
	if (
		factory == nullptr || get_owner() != &actor
		|| (subsidised && !actor.get_rule_set().may_subsidise_factory_domestically())
	) {
		return false;
	}
	factory->set_subsidised(subsidised);
	return true;
}

bool State::set_factory_hiring_priority(
	BuildingType const& building_type, CountryInstance const& actor, const uint8_t priority
) {
	FactoryProducer* const factory = get_factory(building_type);
	if (
		factory == nullptr || get_owner() != &actor || !actor.get_rule_set().may_set_factory_priority_domestically()
	) {
		return false;
	}
	factory->set_hiring_priority(priority);
	return true;
}

bool State::destroy_factory(BuildingType const& building_type, CountryInstance& actor) {
	FactoryProducer* const factory = get_factory(building_type);
	if (
		factory == nullptr || get_owner() != &actor
		// Stopping what isn't built yet doesn't destroy anything
		|| (factory->is_built() && !actor.get_rule_set().may_destroy_factory_domestically())
	) {
		return false;
	}
	factory->cancel_construction();
	actor.add_to_cash_stockpile(factory->take_budget());
	std::erase_if(factories, [factory](memory::unique_ptr<FactoryProducer> const& other) -> bool {
		return other.get() == factory;
	});
	return true;
}

bool State::add_starting_factory(
	BuildingType const& building_type, const building_level_t level, MarketInstance const& market_instance
) {
	if (building_type.production_type == nullptr || level <= building_level_t(0)) {
		return false;
	}

	const fixed_point_t budget = type_safe::get(level)
		* FactoryProducer::calculate_starting_budget(*building_type.production_type, market_instance);
	if (FactoryProducer* const factory = get_factory(building_type)) {
		factory->building.set_level(factory->building.get_level() + level);
		factory->add_to_budget(budget);
	} else {
		factories.push_back(memory::make_unique<FactoryProducer>(building_type, level, budget));
	}
	return true;
}

void State::_hire(memory::vector<worker_pool_t>& worker_pools) {
	CountryInstance const* const owner_ptr = get_owner();
	const auto is_available = [owner_ptr](Pop const& pop) -> bool {
		return pop.get_unemployed() > 0 && pop.get_location().get_owner() == owner_ptr;
	};
	for (worker_pool_t& pool : worker_pools) {
		for (Pop const& pop : pops_cache_by_type[pool.pop_type_index]) {
			if (is_available(pop)) {
				pool.available_count += type_safe::get(pop.get_unemployed());
			}
		}
	}

	struct vacancy_t {
		FactoryProducer& factory;
		size_t job_index;
		int64_t wanted_count;
	};
	memory::vector<vacancy_t> vacancies;

	for (int32_t priority = FactoryProducer::MAX_HIRING_PRIORITY; priority >= 0; --priority) {
		// Clerks only fill part of a factory and craftsmen fill the rest, so craftsmen, who increase throughput, come last
		for (const bool is_throughput_pass : { false, true }) {
			for (worker_pool_t& pool : worker_pools) {
				vacancies.clear();
				int64_t total_wanted_count = 0;
				for (memory::unique_ptr<FactoryProducer> const& factory : factories) {
					if (factory->get_hiring_priority() != priority) {
						continue;
					}
					const int64_t wanted_by_factory = factory->get_wanted_employee_count();
					const std::span<const Job> jobs = factory->production_type.get_jobs();
					for (size_t job_index = 0; job_index < jobs.size(); ++job_index) {
						Job const& job = jobs[job_index];
						if (
							job.pop_type_index != pool.pop_type_index
							|| (job.effect_type == Job::effect_t::THROUGHPUT) != is_throughput_pass
						) {
							continue;
						}
						const int64_t free_places = wanted_by_factory - factory->get_total_employee_count();
						const int64_t wanted_count = is_throughput_pass
							? free_places
							: std::min(free_places, fp::multiply_truncate(wanted_by_factory, job.amount));
						if (wanted_count > 0) {
							vacancies.push_back({ *factory, job_index, wanted_count });
							total_wanted_count += wanted_count;
						}
					}
				}

				const int64_t available_count = pool.available_count - pool.hired_count;
				if (total_wanted_count <= 0 || available_count <= 0) {
					continue;
				}
				// Without enough workers every factory gets the same proportion of what it wants
				const int64_t count_to_hire = std::min(available_count, total_wanted_count);
				for (vacancy_t const& vacancy : vacancies) {
					const int64_t count = vacancy.wanted_count * count_to_hire / total_wanted_count;
					vacancy.factory.hire(vacancy.job_index, count);
					pool.hired_count += count;
				}
			}
		}
	}

	// All pops of a type find work in the same proportion, so it doesn't matter in which of the factories they are
	for (worker_pool_t const& pool : worker_pools) {
		if (pool.hired_count <= 0) {
			continue;
		}
		int64_t available_count_left = pool.available_count;
		int64_t hired_count_left = pool.hired_count;
		for (Pop& pop : pops_cache_by_type[pool.pop_type_index]) {
			if (!is_available(pop)) {
				continue;
			}
			// Rounding errors move on to the next pop, so that exactly as many are employed as the factories have
			const int64_t pop_available_count = type_safe::get(pop.get_unemployed());
			const int64_t count = pop_available_count * hired_count_left / available_count_left;
			available_count_left -= pop_available_count;
			hired_count_left -= count;
			if (count > 0) {
				factory_workers.push_back({ pop, count });
				pop.hire(pop_size_t(static_cast<int32_t>(count)));
			}
		}
	}
}

void State::_pay_workers(memory::vector<worker_pool_t> const& worker_pools) {
	for (factory_worker_t const& worker : factory_workers) {
		Pop& pop = worker.pop;
		for (worker_pool_t const& pool : worker_pools) {
			if (pool.pop_type_index == pop.get_type().index) {
				const fixed_point_t income = pool.income * fp::from_fraction(worker.count, pool.hired_count);
				if (income > 0) {
					pop.add_factory_worker_income(income);
				}
				break;
			}
		}
	}
}

void State::_pay_owners(memory::vector<owner_pool_t> const& owner_pools) {
	for (owner_pool_t const& pool : owner_pools) {
		if (pool.income <= 0) {
			continue;
		}
		const int64_t owner_count = type_safe::get(get_population_by_type()[pool.pop_type_index]);
		for (Pop& pop : pops_cache_by_type[pool.pop_type_index]) {
			const fixed_point_t income =
				pool.income * fp::from_fraction(static_cast<int64_t>(type_safe::get(pop.get_size())), owner_count);
			if (income > 0) {
				pop.add_factory_owner_income(income);
			}
		}
	}
}

void State::state_tick(
	const Date today,
	MarketInstance& market_instance,
	ModifierEffectCache const& modifier_effect_cache,
	memory::vector<fixed_point_t>& reusable_vector
) {
	if (factories.empty()) {
		return;
	}

	factory_workers.clear();
	for (memory::unique_ptr<FactoryProducer> const& factory : factories) {
		factory->collect_market_results();
		factory->clear_employees();
		factory->building.tick(today);
	}

	CountryInstance* const owner_ptr = get_owner();
	if (owner_ptr == nullptr) {
		return;
	}
	CountryInstance& owner = *owner_ptr;

	const auto get_average_in_provinces = [this](ModifierEffect const& effect) -> fixed_point_t {
		fixed_point_t sum = 0;
		for (ProvinceInstance const& province : provinces) {
			sum += province.get_modifier_effect_value(effect);
		}
		return sum / static_cast<int32_t>(provinces.size());
	};
	const factory_state_values_t state_values {
		.owner = owner,
		.country_to_report_economy_nullable = capital->get_country_to_report_economy(),
		.modifier_effect_cache = modifier_effect_cache,
		.input_modifier = owner.get_modifier_effect_value(*modifier_effect_cache.get_factory_input_tech())
			+ owner.get_modifier_effect_value(*modifier_effect_cache.get_factory_input_country())
			+ get_average_in_provinces(*modifier_effect_cache.get_local_factory_input()),
		.output_modifier = owner.get_modifier_effect_value(*modifier_effect_cache.get_factory_output_tech())
			+ owner.get_modifier_effect_value(*modifier_effect_cache.get_factory_output_country())
			+ get_average_in_provinces(*modifier_effect_cache.get_local_factory_output()),
		.throughput_modifier = owner.get_modifier_effect_value(*modifier_effect_cache.get_factory_throughput_tech())
			+ owner.get_modifier_effect_value(*modifier_effect_cache.get_factory_throughput_country())
			+ get_average_in_provinces(*modifier_effect_cache.get_local_factory_throughput()),
		.maintenance_modifier = owner.get_modifier_effect_value(*modifier_effect_cache.get_factory_maintenance())
	};

	memory::vector<worker_pool_t> worker_pools;
	memory::vector<owner_pool_t> owner_pools;
	const auto get_pool = []<typename T>(memory::vector<T>& pools, const pop_type_index_t pop_type_index) -> T& {
		for (T& pool : pools) {
			if (pool.pop_type_index == pop_type_index) {
				return pool;
			}
		}
		return pools.emplace_back(T { .pop_type_index = pop_type_index });
	};
	for (memory::unique_ptr<FactoryProducer> const& factory : factories) {
		for (Job const& job : factory->production_type.get_jobs()) {
			get_pool(worker_pools, job.pop_type_index);
		}
	}
	_hire(worker_pools);

	const auto get_minimum_wage = [&owner](PopType const& pop_type, const int64_t count) -> fixed_point_t {
		return owner.calculate_minimum_wage_base(pop_type) * fp::from_fraction(
			count, static_cast<int64_t>(type_safe::get(Pop::size_denominator))
		);
	};

	for (memory::unique_ptr<FactoryProducer> const& factory : factories) {
		ProductionType const& production_type = factory->production_type;
		const std::span<const Job> jobs = production_type.get_jobs();
		const std::span<const int64_t> employees_per_job = factory->get_employees_per_job();

		fixed_point_t minimum_wages = 0;
		int64_t employee_count = 0;
		for (size_t job_index = 0; job_index < jobs.size(); ++job_index) {
			const int64_t count = employees_per_job[job_index];
			if (count > 0) {
				// Someone was hired, so there is a pop of this type
				PopType const& pop_type = pops_cache_by_type[jobs[job_index].pop_type_index].front().get().get_type();
				minimum_wages += get_minimum_wage(pop_type, count);
				employee_count += count;
			}
		}

		const pop_sum_t owner_count = production_type.owner.has_value()
			? get_population_by_type()[production_type.owner->pop_type_index]
			: pop_sum_t(0);
		const FactoryProducer::payout_t payout = factory->produce_and_trade(
			state_values, market_instance, owner_count, get_total_population(), minimum_wages, reusable_vector
		);

		// The owners get at most half, the same as for farms and mines
		fixed_point_t owner_income = 0;
		if (owner_count > pop_sum_t(0)) {
			owner_income = employee_count <= 0
				? payout.shared_profit
				: payout.shared_profit * std::min(
					fp::from_fraction(2 * type_safe::get(owner_count), employee_count), fixed_point_t::_0_50
				);
			get_pool(owner_pools, production_type.owner->pop_type_index).income += owner_income;
		}
		const fixed_point_t shared_by_workers = payout.shared_profit - owner_income;
		if (employee_count <= 0) {
			factory->add_to_budget(shared_by_workers);
			continue;
		}
		for (size_t job_index = 0; job_index < jobs.size(); ++job_index) {
			const int64_t count = employees_per_job[job_index];
			if (count <= 0) {
				continue;
			}
			const pop_type_index_t pop_type_index = jobs[job_index].pop_type_index;
			fixed_point_t income = shared_by_workers * fp::from_fraction(count, employee_count);
			if (minimum_wages > 0) {
				PopType const& pop_type = pops_cache_by_type[pop_type_index].front().get().get_type();
				income += payout.minimum_wages * (get_minimum_wage(pop_type, count) / minimum_wages);
			}
			get_pool(worker_pools, pop_type_index).income += income;
		}
	}

	_pay_workers(worker_pools);
	_pay_owners(owner_pools);
}

// Whether two provinces in the same region should be grouped into the same state or not.
static bool provinces_belong_in_same_state(ProvinceInstance const& lhs, ProvinceInstance const& rhs) {
	return lhs.get_owner() == rhs.get_owner() && lhs.get_colony_status() == rhs.get_colony_status();
}

StateSet::StateSet(Region const& new_region) : region { new_region } {}

size_t StateSet::get_state_count() const {
	return states.size();
}

void StateSet::state_tick(
	const Date today,
	MarketInstance& market_instance,
	ModifierEffectCache const& modifier_effect_cache,
	memory::vector<fixed_point_t>& reusable_vector
) {
	for (State& state : states) {
		state.state_tick(today, market_instance, modifier_effect_cache, reusable_vector);
	}
}

void StateSet::update_gamestate(const Date today) {
	for (State& state : states) {
		state.update_gamestate(today);
	}
}

bool StateManager::add_state_set(
	MapInstance& map_instance, Region const& region,
	PopsAggregateDeps const& pops_aggregate_deps,
	forwardable_span<const Strata> strata_keys,
	forwardable_span<const PopType> pop_type_keys
) {
	OV_ERR_FAIL_COND_V_MSG(region.is_meta, false, memory::fmt::format("Cannot use meta region \"{}\" as state template!", region));
	OV_ERR_FAIL_COND_V_MSG(region.empty(), false, memory::fmt::format("Cannot use empty region \"{}\" as state template!", region));

	memory::vector<memory::vector<std::reference_wrapper<ProvinceInstance>>> temp_provinces;

	for (ProvinceDefinition const& province : region.get_provinces()) {
		ProvinceInstance& province_instance = map_instance.get_province_instance_by_definition(province);

		// add to existing state if shared owner & status...
		for (memory::vector<std::reference_wrapper<ProvinceInstance>>& provinces : temp_provinces) {
			if (provinces_belong_in_same_state(provinces.front(), province_instance)) {
				provinces.push_back(province_instance);
				// jump to the end of the outer loop, skipping the new state code
				goto loop_end;
			}
		}

		// ...otherwise start a new state
		temp_provinces.push_back({ province_instance });

	loop_end:;
		/* Either the province was added to an existing state and the program jumped to here,
		 * or it was used to create a new state and the program arrived here normally. */
	}

	state_sets.emplace_back(region);

	StateSet& state_set = state_sets.back();

	// Reserve space for the maximum number of states (one per province)
	state_set.states.reserve(region.size());

	for (memory::vector<std::reference_wrapper<ProvinceInstance>>& provinces : temp_provinces) {
		ProvinceInstance& capital = provinces.front();

		State& state = *state_set.states.emplace(
			/* TODO: capital province logic */
			state_set, &capital,
			std::move(provinces), capital.get_colony_status(),
			pops_aggregate_deps
		);

		for (ProvinceInstance& province : state.get_provinces()) {
			province.set_state(&state);
		}
	}

	return true;
}

bool StateManager::generate_states(
	MapDefinition const& map_definition,
	MapInstance& map_instance,
	PopsAggregateDeps const& pops_aggregate_deps,
	forwardable_span<const Strata> strata_keys,
	forwardable_span<const PopType> pop_type_keys
) {
	state_sets.clear();
	state_sets.reserve(map_definition.get_region_count());

	bool ret = true;
	size_t state_count = 0;

	for (Region const& region : map_definition.get_regions()) {
		if (!region.is_meta) {
			if (add_state_set(
				map_instance,
				region,
				pops_aggregate_deps,
				strata_keys,
				pop_type_keys
			)) {
				state_count += state_sets.back().get_state_count();
			} else {
				ret = false;
			}
		}
	}

	SPDLOG_INFO("Generated {} states across {} state sets.", state_count, state_sets.size());

	return ret;
}

void StateManager::reset() {
	state_sets.clear();
}

void StateManager::update_gamestate(const Date today) {
	for (StateSet& state_set : state_sets) {
		state_set.update_gamestate(today);
	}
}

fmt::format_context::iterator fmt::formatter<State>::format(State const& state, fmt::format_context& ctx) const {
	return formatter<string_view>::format(state.get_identifier(), ctx);
}