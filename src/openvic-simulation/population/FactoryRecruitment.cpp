#include "FactoryRecruitment.hpp"

#include <algorithm>
#include <functional>
#include <span>

#include "openvic-simulation/core/memory/Vector.hpp"
#include "openvic-simulation/core/object/FixedPoint/Math.hpp"
#include "openvic-simulation/economy/BuildingType.hpp"
#include "openvic-simulation/economy/production/FactoryProducer.hpp"
#include "openvic-simulation/economy/production/ProductionType.hpp"
#include "openvic-simulation/map/MapInstance.hpp"
#include "openvic-simulation/map/ProvinceInstance.hpp"
#include "openvic-simulation/map/State.hpp"
#include "openvic-simulation/population/Pop.hpp"
#include "openvic-simulation/population/PopDeps.hpp"
#include "openvic-simulation/population/PopManager.hpp"
#include "openvic-simulation/population/PopType.hpp"

using namespace OpenVic;

static constexpr int32_t DAYS_BETWEEN_RECRUITMENTS = 30;
// The jobless are the first to go. The others leave so slowly that farms and mines don't empty out.
static constexpr fixed_point_t MONTHLY_SHARE_OF_JOBLESS = fixed_point_t(5) / 100;
static constexpr fixed_point_t MONTHLY_SHARE_OF_WORKING = fixed_point_t(5) / 1000;
// For judging whether a new factory would find workers
static constexpr int32_t MONTHS_TO_LOOK_AHEAD = 12;

namespace {
	struct wanted_workers_t {
		pop_type_index_t pop_type_index;
		int64_t count;
		// Craftsmen, who also do what there aren't enough clerks for. See State::_hire.
		bool takes_remaining_jobs;
	};
}

// How many workers of each type the jobs of a factory of this size are for
static void add_wanted_workers(
	memory::vector<wanted_workers_t>& wanted_workers, ProductionType const& production_type, const int64_t workforce
) {
	for (Job const& job : production_type.get_jobs()) {
		const bool takes_remaining_jobs = job.effect_type == Job::effect_t::THROUGHPUT;
		const int64_t count = takes_remaining_jobs ? 0 : fp::multiply_truncate(workforce, job.amount);
		const auto it = std::find_if(
			wanted_workers.begin(), wanted_workers.end(),
			[&job](wanted_workers_t const& wanted) -> bool { return wanted.pop_type_index == job.pop_type_index; }
		);
		if (it == wanted_workers.end()) {
			wanted_workers.push_back({ job.pop_type_index, count, takes_remaining_jobs });
		} else {
			it->count += count;
			it->takes_remaining_jobs |= takes_remaining_jobs;
		}
	}
}

static bool is_factory_worker(std::span<const wanted_workers_t> wanted_workers, PopType const& pop_type) {
	return pop_type.can_work_factory || std::any_of(
		wanted_workers.begin(), wanted_workers.end(),
		[&pop_type](wanted_workers_t const& wanted) -> bool { return wanted.pop_type_index == pop_type.index; }
	);
}

// Farmers and labourers, but not slaves
static bool is_candidate(State const& state, std::span<const wanted_workers_t> wanted_workers, Pop const& pop) {
	PopType const& pop_type = pop.get_type();
	if (pop_type.is_slave || pop.get_location().get_owner() != state.get_owner()) {
		return false;
	}
	if (is_factory_worker(wanted_workers, pop_type)) {
		return false;
	}
	ProductionType const* const production_type = pop.get_location().get_rgo().get_production_type_nullable();
	if (production_type == nullptr) {
		return false;
	}
	const std::span<const Job> jobs = production_type->get_jobs();
	return std::any_of(
		jobs.begin(), jobs.end(), [&pop_type](Job const& job) -> bool { return job.pop_type_index == pop_type.index; }
	);
}

int64_t OpenVic::count_potential_factory_workers(State const& state, ProductionType const& production_type) {
	memory::vector<wanted_workers_t> wanted_workers;
	add_wanted_workers(wanted_workers, production_type, 0);
	int64_t needed_elsewhere = 0;
	for (memory::unique_ptr<FactoryProducer> const& factory : state.get_factories()) {
		add_wanted_workers(wanted_workers, factory->production_type, 0);
		if (!factory->is_closed()) {
			needed_elsewhere += factory->get_wanted_employee_count() - factory->get_total_employee_count();
		}
		if (factory->building.is_expansion_in_progress()) {
			needed_elsewhere += type_safe::get(factory->production_type.base_workforce_size);
		}
	}

	int64_t count = 0;
	for (auto const& pops : state.get_pops_cache_by_type()) {
		for (Pop const& pop : pops) {
			if (pop.get_location().get_owner() != state.get_owner()) {
				continue;
			}
			const int64_t jobless_count = type_safe::get(pop.get_unemployed());
			if (is_factory_worker(wanted_workers, pop.get_type())) {
				count += jobless_count;
			} else if (is_candidate(state, wanted_workers, pop)) {
				const int64_t working_count = type_safe::get(pop.get_size()) - jobless_count;
				count += fp::multiply_truncate(jobless_count, MONTHLY_SHARE_OF_JOBLESS * MONTHS_TO_LOOK_AHEAD)
					+ fp::multiply_truncate(working_count, MONTHLY_SHARE_OF_WORKING * MONTHS_TO_LOOK_AHEAD);
			}
		}
	}
	return std::max<int64_t>(count - needed_elsewhere, 0);
}

static void recruit_in_state(State& state, PopManager const& pop_manager, PopDeps const& pop_deps) {
	memory::vector<wanted_workers_t> wanted_workers;
	int64_t free_jobs = 0;
	for (memory::unique_ptr<FactoryProducer> const& factory : state.get_factories()) {
		// Factories which are closed or make a loss don't want anyone, or fewer people
		add_wanted_workers(wanted_workers, factory->production_type, factory->get_wanted_employee_count());
		free_jobs += factory->get_wanted_employee_count();
	}
	// Jobless factory workers are hired before anyone else is needed
	for (wanted_workers_t const& wanted : wanted_workers) {
		const int64_t population = type_safe::get(state.get_population_by_type()[wanted.pop_type_index]);
		free_jobs -= wanted.takes_remaining_jobs ? population : std::min(population, wanted.count);
	}

	memory::vector<std::reference_wrapper<Pop>> rural_pops, craftsmen;
	for (auto const& pops : state.get_pops_cache_by_type()) {
		for (Pop& pop : pops) {
			if (pop.get_location().is_occupied() || pop.get_location().get_owner() != state.get_owner()) {
				continue;
			}
			if (is_candidate(state, wanted_workers, pop)) {
				rural_pops.push_back(pop);
			} else if (std::any_of(
				wanted_workers.begin(), wanted_workers.end(), [&pop](wanted_workers_t const& wanted) -> bool {
					return wanted.takes_remaining_jobs && wanted.pop_type_index == pop.get_type().index;
				}
			)) {
				craftsmen.push_back(pop);
			}
		}
	}
	// The largest first, so that a few free jobs don't create lots of tiny pops
	for (memory::vector<std::reference_wrapper<Pop>>* const pops : { &rural_pops, &craftsmen }) {
		std::stable_sort(pops->begin(), pops->end(), [](Pop const& lhs, Pop const& rhs) -> bool {
			return lhs.get_size() > rhs.get_size();
		});
	}

	// Returns how many people changed their type
	const auto recruit = [&pop_deps](
		std::span<const std::reference_wrapper<Pop>> pops, PopType const& target, const int64_t max_count
	) -> int64_t {
		int64_t count_left = max_count;
		for (const bool takes_jobless : { true, false }) {
			for (Pop& pop : pops) {
				if (count_left <= 0) {
					return max_count;
				}
				const int64_t jobless_count = type_safe::get(pop.get_unemployed());
				const int64_t size = type_safe::get(pop.get_size());
				fixed_point_t share = takes_jobless ? MONTHLY_SHARE_OF_JOBLESS : MONTHLY_SHARE_OF_WORKING;
				if (pop.get_type().strata != target.strata) {
					// Clerks have to be able to read
					share *= pop.get_literacy();
				}
				const int64_t count = std::min({
					fp::multiply_truncate(takes_jobless ? jobless_count : size - jobless_count, share),
					count_left,
					// Armies keep pointers to pops, so they never become empty
					size - 1
				});
				if (count > 0) {
					pop.get_location().add_people_from(pop, target, pop_size_t(static_cast<int32_t>(count)), pop_deps);
					count_left -= count;
				}
			}
		}
		return max_count - count_left;
	};

	// Craftsmen do the work of missing clerks, so they come last
	for (wanted_workers_t const& wanted : wanted_workers) {
		if (wanted.takes_remaining_jobs) {
			continue;
		}
		PopType const& target = *pop_manager.get_pop_type_by_index(wanted.pop_type_index);
		int64_t wanted_count = wanted.count - type_safe::get(state.get_population_by_type()[wanted.pop_type_index]);
		// A craftsman who becomes a clerk leaves their job to someone else, so the number of free jobs stays the same
		wanted_count -= recruit(craftsmen, target, std::max<int64_t>(wanted_count, 0));
		free_jobs -= recruit(rural_pops, target, std::max<int64_t>(std::min(wanted_count, free_jobs), 0));
	}
	for (wanted_workers_t const& wanted : wanted_workers) {
		if (wanted.takes_remaining_jobs) {
			PopType const& target = *pop_manager.get_pop_type_by_index(wanted.pop_type_index);
			free_jobs -= recruit(rural_pops, target, std::max<int64_t>(free_jobs, 0));
		}
	}
}

void OpenVic::tick_factory_recruitment(
	MapInstance& map_instance, PopManager const& pop_manager, PopDeps const& pop_deps, const Date today
) {
	const int64_t day = (today - Date {}).to_int();
	for (StateSet& state_set : map_instance.get_state_manager().get_mutable_state_sets()) {
		for (State& state : state_set.get_mutable_states()) {
			ProvinceInstance const* const capital = state.get_capital();
			// Spread the states over the month so that no single day has to do all the work
			if (
				capital == nullptr || state.get_factories().empty() || state.get_owner() == nullptr || state.is_colonial_state()
				|| (day + type_safe::get(capital->index)) % DAYS_BETWEEN_RECRUITMENTS != 0
			) {
				continue;
			}
			recruit_in_state(state, pop_manager, pop_deps);
		}
	}
}
