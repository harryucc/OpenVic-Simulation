#include "UnitInstanceGroup.hpp"

#include <fmt/std.h>

#include "openvic-simulation/country/CountryInstance.hpp"
#include "openvic-simulation/defines/MilitaryDefines.hpp"
#include "openvic-simulation/map/MapInstance.hpp"
#include "openvic-simulation/map/ProvinceInstance.hpp"
#include "openvic-simulation/military/Battle.hpp"
#include "openvic-simulation/modifier/ModifierEffectCache.hpp"
#include "openvic-simulation/military/Deployment.hpp"
#include "openvic-simulation/military/LeaderTrait.hpp"
#include "openvic-simulation/population/Culture.hpp"
#include "openvic-simulation/population/PopType.hpp"
#include "openvic-simulation/types/OrderedContainersMath.hpp"

using namespace OpenVic;

using enum unit_branch_t;

UnitInstanceGroup::UnitInstanceGroup(
	unique_id_t new_unique_id,
	unit_branch_t new_branch,
	std::string_view new_name,
	CountryInstance& new_country,
	ProvinceInstance& new_location
) : unique_id { new_unique_id },
	branch { new_branch },
	name { new_name },
	country { new_country },
	location { new_location } {
		new_country.add_unit_instance_group(*this);
		new_location.add_unit_instance_group(*this);
	}

void UnitInstanceGroup::update_gamestate() {
	total_organisation = 0;
	total_max_organisation = 0;
	total_strength = 0;
	total_max_strength = 0;

	for (UnitInstance const& unit : units) {
		total_organisation += unit.get_organisation();
		total_max_organisation += unit.get_max_organisation();
		total_strength += unit.get_strength();
		total_max_strength += unit.get_max_strength();
	}
}

void UnitInstanceGroup::tick() {

}

size_t UnitInstanceGroup::get_unit_count() const {
	return units.size();
}

bool UnitInstanceGroup::empty() const {
	return units.empty();
}

size_t UnitInstanceGroup::get_unit_category_count(UnitType::unit_category_t unit_category) const {
	return std::count_if(units.begin(), units.end(), [unit_category](UnitInstance const& unit) {
		return unit.unit_type.unit_category == unit_category;
	});
}

UnitType const* UnitInstanceGroup::get_display_unit_type() const {
	if (units.empty()) {
		return nullptr;
	}

	fixed_point_map_t<UnitType const*> weighted_unit_types;

	for (UnitInstance const& unit : units) {
		UnitType const& unit_type = unit.unit_type;
		weighted_unit_types[&unit_type] += unit_type.weighted_value;
	}

	return get_largest_item_tie_break(
		weighted_unit_types,
		[](UnitType const* lhs, UnitType const* rhs) -> bool {
			return lhs->weighted_value < rhs->weighted_value;
		}
	)->first;
}

bool UnitInstanceGroup::add_unit(UnitInstance& unit) {
	if (unit.get_branch() == branch) {
		units.emplace_back(unit);
		return true;
	} else {
		spdlog::error_s(
			"Trying to add {} unit \"{}\" to {} unit group \"{}\"",
			get_branch_name(unit.get_branch()), unit.get_name(), get_branch_name(branch), get_name()
		);
		return false;
	}
}

bool UnitInstanceGroup::remove_unit(UnitInstance const& unit) {
	auto it = std::find(units.begin(), units.end(), unit);

	if (it != units.end()) {
		units.erase(it);
		return true;
	} else {
		spdlog::error_s(
			"Trying to remove non-existent unit \"{}\" from unit group \"{}\"",
			unit.get_name(), get_name()
		);
		return false;
	}
}

void UnitInstanceGroup::set_name(std::string_view new_name) {
	name = new_name;
}

bool UnitInstanceGroup::set_location(ProvinceInstance& new_location) {
	bool ret = true;

	if (location != new_location) {
		ret &= location.get().remove_unit_instance_group(*this);
		location = new_location;
		ret &= new_location.add_unit_instance_group(*this);
	}

	return ret;
}

bool UnitInstanceGroup::set_country(CountryInstance& new_country) {
	bool ret = true;

	if (country != new_country) {
		ret &= country.get().remove_unit_instance_group(*this);
		country = new_country;
		ret &= new_country.add_unit_instance_group(*this);
	}

	return ret;
}

bool UnitInstanceGroup::set_leader(LeaderInstance* new_leader) {
	bool ret = true;

	if (leader != new_leader) {
		if (leader != nullptr) {
			if (leader->unit_instance_group == this) {
				leader->unit_instance_group = nullptr;
			} else {
				spdlog::error_s(
					"Mismatch between leader and unit instance group: group {} has leader {} but the leader has group {}",
					name,
					leader->get_name(),
					leader->get_unit_instance_group() != nullptr ? leader->get_unit_instance_group()->get_name() : "NULL"
				);
				ret = false;
			}
		}

		leader = nullptr;

		if (new_leader != nullptr) {
			if (OV_unlikely(new_leader->branch != branch)) {
				spdlog::error_s(
					"Trying to assign {} leader \"{}\" to {} unit group \"{}\"",
					get_branch_name(new_leader->branch), new_leader->get_name(), get_branch_name(branch), name
				);
				return false;
			}

			if (OV_unlikely(new_leader->country != country)) {
				spdlog::error_s(
					"Trying to assign {} \"{}\" of country \"{}\" to {} \"{}\" of country \"{}\"",
					get_branched_leader_name(new_leader->branch),
					new_leader->get_name(),
					new_leader->country,
					get_branched_unit_group_name(branch),
					name,
					country
				);
				return false;
			}

			if (new_leader->unit_instance_group != nullptr) {
				if (new_leader->unit_instance_group != this) {
					ret &= new_leader->unit_instance_group->set_leader(nullptr);
				} else {
					spdlog::error_s(
						"{} {} already leads {} {}!",
						get_branched_leader_name(new_leader->branch), new_leader->get_name(),get_branched_unit_group_name(branch), name
					);
					ret = false;
				}
			}

			leader = new_leader;
			leader->unit_instance_group = this;
		}
	}

	return ret;
}

// These values are only needed for the UI, so there's no need to pre-calculate and cache them for every unit on every update.
fixed_point_t UnitInstanceGroup::get_organisation_proportion() const {
	return total_max_organisation != 0 ? total_organisation / total_max_organisation : fixed_point_t::_0;
}

fixed_point_t UnitInstanceGroup::get_strength_proportion() const {
	return total_max_strength != 0 ? total_strength / total_max_strength : fixed_point_t::_0;
}

fixed_point_t UnitInstanceGroup::get_average_organisation() const {
	return !units.empty() ? total_organisation / static_cast<int32_t>(units.size()) : fixed_point_t::_0;
}

fixed_point_t UnitInstanceGroup::get_average_max_organisation() const {
	return !units.empty() ? total_max_organisation / static_cast<int32_t>(units.size()) : fixed_point_t::_0;
}

bool UnitInstanceGroup::is_moving() const {
	return !path.empty();
}

ProvinceInstance const* UnitInstanceGroup::get_movement_destination_province() const {
	return !path.empty() ? &path.back().get() : nullptr;
}

bool UnitInstanceGroup::is_in_combat() const {
	return combat_since.has_value();
}

UnitInstanceGroupBranched<LAND>::UnitInstanceGroupBranched(
	unique_id_t new_unique_id,
	std::string_view new_name,
	CountryInstance& new_country,
	ProvinceInstance& new_location
) : UnitInstanceGroup { new_unique_id, LAND, new_name, new_country, new_location } {}

void UnitInstanceGroupBranched<LAND>::update_gamestate() {
	UnitInstanceGroup::update_gamestate();
}

void UnitInstanceGroupBranched<LAND>::tick(MilitaryDefines const& military_defines) {
	UnitInstanceGroup::tick();

	if (is_moving()) {
		dig_in_level = 0;
		dig_in_time = {};
	} else if (!is_in_combat() && dig_in_level < get_country().get_dig_in_cap()) {
		dig_in_time = dig_in_time + Timespan(1);
		if (dig_in_time >= military_defines.get_dig_in_increase_each_days()) {
			++dig_in_level;
			dig_in_time = {};
		}
	}
}

void UnitInstanceGroupBranched<LAND>::lose_dig_in_level() {
	if (dig_in_level > 0) {
		--dig_in_level;
	}
}

UnitInstanceGroupBranched<NAVAL>::UnitInstanceGroupBranched(
	unique_id_t new_unique_id,
	std::string_view new_name,
	CountryInstance& new_country,
	ProvinceInstance& new_location
) : UnitInstanceGroup { new_unique_id, NAVAL, new_name, new_country, new_location } {}

void UnitInstanceGroupBranched<NAVAL>::update_gamestate() {
	UnitInstanceGroup::update_gamestate();
}

void UnitInstanceGroupBranched<NAVAL>::tick() {
	UnitInstanceGroup::tick();
}

fixed_point_t UnitInstanceGroupBranched<NAVAL>::get_total_consumed_supply() const {
	fixed_point_t total_consumed_supply = 0;

	for (ShipInstance const& ship : get_ship_instances()) {
		total_consumed_supply += ship.get_ship_type().supply_consumption_score;
	}

	return total_consumed_supply;
}

Pop* UnitInstanceManager::recruit_pop_in(ProvinceInstance& province, const bool is_rebel) const {
	if (is_rebel) {
		for (auto& pop : province.get_mutable_pops()) {
			if (pop.get_rebel_type() != nullptr && pop.try_recruit()) {
				return &pop;
			}
		}
	} else {
		for (auto& pop : province.get_mutable_pops()) {
			if (pop.get_type().can_be_recruited && pop.try_recruit()) {
				/*
				Victoria 2 does not respect cultural restrictions when applying history.
				*/
				return &pop;
			}
		}
	}

	//fallback to understrength pops
	if (is_rebel) {
		for (auto& pop : province.get_mutable_pops()) {
			if (pop.get_rebel_type() != nullptr && pop.try_recruit_understrength()) {
				return &pop;
			}
		}
	} else {
		for (auto& pop : province.get_mutable_pops()) {
			if (pop.get_type().can_be_recruited && pop.try_recruit_understrength()) {
				/*
				Victoria 2 does not respect cultural restrictions when applying history.
				*/
				return &pop;
			}
		}
	}

	return nullptr;
}

template<unit_branch_t Branch>
UnitInstanceBranched<Branch>& UnitInstanceManager::generate_unit_instance(
	UnitDeployment<Branch> const& unit_deployment,
	MapInstance& map_instance,
	const bool is_rebel
) {
	UnitInstanceBranched<Branch>& unit_instance = *get_unit_instances<Branch>().insert(
		[this, &unit_deployment, &map_instance, is_rebel]() -> UnitInstanceBranched<Branch> {
			if constexpr (Branch == LAND) {
				RegimentDeployment const& regiment_deployment = unit_deployment;
				ProvinceInstance& province = map_instance.get_province_instance_by_definition(*regiment_deployment.get_home());
				Pop* const pop_ptr = recruit_pop_in(province, is_rebel);
				if (pop_ptr == nullptr) {		
					spdlog::warn_s(
						"Regiment {} in province {} lacks backing pop.", regiment_deployment.get_name(), province.get_identifier()
					);
				}

				return {
					unique_id_counter++,
					unit_deployment.get_name(),
					unit_deployment.type,
					pop_ptr,
					false
				};
			} else if constexpr (Branch == NAVAL) {
				return {
					unique_id_counter++,
					unit_deployment.get_name(),
					unit_deployment.type
				};
			}
		}()
	);

	unit_instance_map.emplace(unit_instance.unique_id, unit_instance);

	return unit_instance;
}

template<unit_branch_t Branch>
bool UnitInstanceManager::generate_unit_instance_group(
	MapInstance& map_instance, CountryInstance& country, UnitDeploymentGroup<Branch> const& unit_deployment_group
) {
	if (unit_deployment_group.get_units().empty()) {
		spdlog::error_s(
			"Trying to generate unit group \"{}\" with no units for country \"{}\"",
			unit_deployment_group.get_name(), country
		);
		return false;
	}
	
	ProvinceInstance& location = map_instance.get_province_instance_by_definition(unit_deployment_group.get_location());
	UnitInstanceGroupBranched<Branch>& unit_instance_group = *get_unit_instance_groups<Branch>().emplace(
		unique_id_counter++,
		unit_deployment_group.get_name(),
		country,
		location
	);
	unit_instance_group_map.emplace(unit_instance_group.unique_id, unit_instance_group);

	bool ret = true;

	for (UnitDeployment<Branch> const& unit_deployment : unit_deployment_group.get_units()) {
		ret &= unit_instance_group.add_unit(
			generate_unit_instance(unit_deployment, map_instance, country.is_rebel_country())
		);
	}

	ret &= unit_instance_group.set_country(country);

	if (unit_deployment_group.get_leader_index().has_value()) {
		memory::vector<std::reference_wrapper<LeaderInstance>>& leaders = country.get_leaders<Branch>();
		auto it = leaders.begin();

		advance(it, *unit_deployment_group.get_leader_index());

		if (it < leaders.end()) {
			ret &= unit_instance_group.set_leader(&it->get());
		} else {
			spdlog::error_s(
				"Invalid leader index {} for unit group \"{}\" for country \"{}\"",
				*unit_deployment_group.get_leader_index(), unit_deployment_group.get_name(), country
			);
			ret = false;
		}
	}

	return ret;
}

template<typename T>
void UnitInstanceManager::generate_leader(CountryInstance& country, T&& leader_base) {
	LeaderInstance& leader_instance = *leaders.emplace(
		unique_id_counter++,
		std::forward<T>(leader_base),
		country
	);
	leader_instance_map.emplace(leader_instance.unique_id, leader_instance);
	country.add_leader(leader_instance);

	if (leader_instance.get_picture().empty() && country.get_primary_culture() != nullptr) {
		leader_instance.set_picture(culture_manager.get_leader_picture_name(
			country.get_primary_culture()->group.get_leader(), leader_instance.branch
		));
	}
}

UnitInstanceManager::UnitInstanceManager(
	CultureManager const& new_culture_manager,
	LeaderTraitManager const& new_leader_trait_manager,
	MilitaryDefines const& new_military_defines,
	BuildingTypeManager const& new_building_type_manager,
	ModifierEffectCache const& new_modifier_effect_cache
) : culture_manager { new_culture_manager },
	leader_trait_manager { new_leader_trait_manager },
	military_defines { new_military_defines },
	modifier_effect_cache { new_modifier_effect_cache },
	movement { new_building_type_manager, new_military_defines, new_modifier_effect_cache } {}

bool UnitInstanceManager::generate_deployment(
	MapInstance& map_instance, CountryInstance& country, Deployment const& deployment
) {
	bool ret = true;

	for (LeaderBase const& leader : deployment.get_leaders()) {
		generate_leader(country, leader);
	}

	const auto generate_group = [this, &map_instance, &country, &ret, &deployment]<unit_branch_t Branch>() -> void {
		for (UnitDeploymentGroup<Branch> const& unit_deployment_group : deployment.get_unit_deployment_groups<Branch>()) {
			ret &= generate_unit_instance_group(map_instance, country, unit_deployment_group);
		}
	};

	generate_group.template operator()<LAND>();
	generate_group.template operator()<NAVAL>();

	return ret;
}

void UnitInstanceManager::update_gamestate() {
	for (ArmyInstance& army : armies) {
		army.update_gamestate();
	}
	for (NavyInstance& navy : navies) {
		navy.update_gamestate();
	}
}

void UnitInstanceManager::tick(MapInstance& map_instance, Date today) {
	for (ArmyInstance& army : armies) {
		army.tick(military_defines);
		tick_movement(map_instance, army, today);
		recover_organisation(army);
	}
	for (NavyInstance& navy : navies) {
		navy.tick();
		tick_movement(map_instance, navy, today);
		recover_organisation(navy);
	}
	if (today.is_month_start()) {
		for (ArmyInstance& army : armies) {
			reinforce(army);
		}
		for (NavyInstance& navy : navies) {
			reinforce(navy);
		}
	}
}

void UnitInstanceManager::stop_moving(UnitInstanceGroup& group) {
	group.path.clear();
	group.movement_progress = 0;
	group.movement_required = 0;
	group.movement_arrival_date = {};
	group.retreating = false;
}

bool UnitInstanceManager::can_take_orders(UnitInstanceGroup const& group) const {
	return !group.is_in_combat() && !group.is_retreating();
}

void UnitInstanceManager::recover_organisation(UnitInstanceGroup& group) {
	if (group.is_in_combat()) {
		return;
	}
	// The original recovers this much a day, up to a limit which depends on the spending. Supplies aren't used yet.
	const fixed_point_t recovery = group.get_country().get_organisation_regain() / 5;
	const fixed_point_t spending = group.branch == LAND
		? group.get_country().get_army_spending_slider_value().get_value_untracked()
		: group.get_country().get_navy_spending_slider_value().get_value_untracked();
	const fixed_point_t limit = fixed_point_t::_0_25 + spending * 3 / 4;
	for (UnitInstance& unit : group.units) {
		const fixed_point_t missing = unit.get_max_organisation() * limit - unit.get_organisation();
		if (missing > 0) {
			unit.change_organisation(std::min(recovery, missing));
		}
	}
}

void UnitInstanceManager::reinforce(UnitInstanceGroup& group) {
	CountryInstance const& country = group.get_country();
	const auto set_max_organisation = [&country](UnitInstance& unit, auto const& base_effects, auto const& type_effects) -> void {
		unit.set_max_organisation((
			unit.unit_type.default_organisation
			+ country.get_modifier_effect_value(*base_effects.get_default_organisation())
			+ country.get_modifier_effect_value(*type_effects.get_default_organisation())
		) * (unit.unit_type.branch == LAND ? country.get_land_organisation() : country.get_naval_organisation()));
	};

	if (group.branch == NAVAL) {
		for (ShipInstance& ship : static_cast<NavyInstance&>(group).get_ship_instances()) {
			set_max_organisation(
				ship, modifier_effect_cache.get_navy_base_effects(),
				modifier_effect_cache.get_ship_type_effects()[ship.get_ship_type().index]
			);
		}
		return;
	}

	ProvinceInstance const& province = group.get_location();
	// New men hardly reach armies in enemy land
	const fixed_point_t location_factor = province.get_controller() != &country ? fixed_point_t::_0_10
		: province.get_owner() == &country ? fixed_point_t::_2 : fixed_point_t::_1;
	const fixed_point_t strength = military_defines.get_reinforce_speed() * location_factor
		* (1 + country.get_modifier_effect_value(*modifier_effect_cache.get_reinforce_rate()))
		* (1 + country.get_modifier_effect_value(*modifier_effect_cache.get_reinforce_speed()));

	for (RegimentInstance& regiment : static_cast<ArmyInstance&>(group).get_regiment_instances()) {
		set_max_organisation(
			regiment, modifier_effect_cache.get_army_base_effects(),
			modifier_effect_cache.get_regiment_type_effects()[regiment.get_regiment_type().index]
		);
		if (group.is_in_combat() || group.is_retreating()) {
			continue;
		}
		// Pops which shrank can't fill all their regiments any more
		Pop const* const pop = regiment.get_pop();
		const fixed_point_t share = pop == nullptr || pop->get_regiment_count() <= pop->get_max_supported_regiments()
			? fixed_point_t::_1
			: fixed_point_t { static_cast<int32_t>(pop->get_max_supported_regiments()) }
				/ static_cast<int32_t>(pop->get_regiment_count());
		regiment.change_strength(std::max(strength * share, fixed_point_t::_0));
	}
}

void UnitInstanceManager::update_movement(MapInstance const& map_instance, UnitInstanceGroup& group, Date today) {
	const fixed_point_t speed = movement.get_speed(group);
	if (group.path.empty() || speed <= 0) {
		stop_moving(group);
		return;
	}

	fixed_point_t remaining = -group.movement_progress;
	ProvinceInstance const* from = &group.location.get();
	for (ProvinceInstance const& to : group.path) {
		const fixed_point_t cost = movement.get_step_cost(map_instance, group, *from, to);
		if (from == &group.location.get()) {
			group.movement_required = cost;
		}
		remaining += cost;
		from = &to;
	}
	group.movement_arrival_date = today + Timespan(std::max((remaining / speed).ceil<int32_t>(), 1));
}

void UnitInstanceManager::tick_movement(MapInstance& map_instance, UnitInstanceGroup& group, Date today) {
	if (!group.is_moving()) {
		return;
	}

	group.movement_progress += movement.get_speed(group);

	while (!group.path.empty()) {
		ProvinceInstance& next = group.path.front();

		// Borders can close while a group is on its way
		if (!movement.can_step(map_instance, group, group.location, next)) {
			memory::vector<std::reference_wrapper<ProvinceInstance>> detour = movement.find_path(
				map_instance, group, group.location, group.path.back()
			);
			stop_moving(group);
			group.path = std::move(detour);
			break;
		}

		const fixed_point_t cost = movement.get_step_cost(map_instance, group, group.location, next);
		if (group.movement_progress < cost) {
			break;
		}
		group.movement_progress -= cost;
		group.path.erase(group.path.begin());
		group.set_location(next);
		group.arrival_date = today;
	}

	update_movement(map_instance, group, today);
}

// Groups made by splitting are numbered, starting with the lowest number which the country isn't using
static memory::string make_group_name(CountryInstance& country, unit_branch_t branch) {
	const auto make_name = [branch](size_t number) -> memory::string {
		const size_t last_two_digits = number % 100;
		const size_t last_digit = number % 10;
		std::string_view suffix = "th";
		if (last_two_digits < 11 || last_two_digits > 13) {
			suffix = last_digit == 1 ? "st" : last_digit == 2 ? "nd" : last_digit == 3 ? "rd" : "th";
		}
		return memory::fmt::format("{}{} {}", number, suffix, branch == LAND ? "Army" : "Fleet");
	};
	const auto is_used = [&country, branch](std::string_view name) -> bool {
		const auto has_name = [name](UnitInstanceGroup const& group) -> bool {
			return group.get_name() == name;
		};
		return branch == LAND
			? std::any_of(country.get_armies().begin(), country.get_armies().end(), has_name)
			: std::any_of(country.get_navies().begin(), country.get_navies().end(), has_name);
	};

	size_t number = 1;
	memory::string name = make_name(number);
	while (is_used(name)) {
		name = make_name(++number);
	}
	return name;
}

UnitInstanceGroup& UnitInstanceManager::create_group(
	CountryInstance& country, unit_branch_t branch, ProvinceInstance& location
) {
	const memory::string name = make_group_name(country, branch);
	const auto create = [this, &country, &name, &location]<unit_branch_t Branch>() -> UnitInstanceGroup& {
		UnitInstanceGroup& new_group = *get_unit_instance_groups<Branch>().emplace(
			unique_id_counter++, name, country, location
		);
		unit_instance_group_map.emplace(new_group.unique_id, new_group);
		return new_group;
	};
	return branch == LAND ? create.template operator()<LAND>() : create.template operator()<NAVAL>();
}

UnitInstanceGroup& UnitInstanceManager::create_group_beside(UnitInstanceGroup const& group) {
	return create_group(group.country, group.branch, group.location);
}

UnitInstanceGroup& UnitInstanceManager::add_new_unit(
	CountryInstance& country, UnitType const& unit_type, ProvinceInstance& location, Pop* pop
) {
	UnitInstance* unit;
	if (unit_type.branch == LAND) {
		unit = &*regiments.insert(RegimentInstance {
			unique_id_counter++, {}, static_cast<RegimentType const&>(unit_type), pop, false
		});
	} else {
		unit = &*ships.insert(ShipInstance { unique_id_counter++, {}, static_cast<ShipType const&>(unit_type) });
	}
	unit_instance_map.emplace(unit->unique_id, *unit);

	UnitInstanceGroup& group = create_group(country, unit_type.branch, location);
	group.add_unit(*unit);
	return group;
}

void UnitInstanceManager::remove_group(UnitInstanceGroup& group) {
	group.set_leader(nullptr);
	group.location.get().remove_unit_instance_group(group);
	group.country.get().remove_unit_instance_group(group);
	unit_instance_group_map.erase(group.unique_id);
	if (group.branch == LAND) {
		armies.erase(armies.get_iterator(static_cast<ArmyInstance*>(&group)));
	} else {
		navies.erase(navies.get_iterator(static_cast<NavyInstance*>(&group)));
	}
}

void UnitInstanceManager::delete_unit(UnitInstance& unit) {
	unit_instance_map.erase(unit.unique_id);
	if (unit.unit_type.branch == LAND) {
		RegimentInstance& regiment = static_cast<RegimentInstance&>(unit);
		if (regiment.get_pop() != nullptr) {
			regiment.get_pop()->release_regiment();
		}
		regiments.erase(regiments.get_iterator(&regiment));
	} else {
		ships.erase(ships.get_iterator(static_cast<ShipInstance*>(&unit)));
	}
}

void UnitInstanceManager::disband_group(UnitInstanceGroup& group) {
	const memory::vector<std::reference_wrapper<UnitInstance>> units = std::move(group.units);
	group.units.clear();
	remove_group(group);
	for (UnitInstance& unit : units) {
		delete_unit(unit);
	}
}

void UnitInstanceManager::disband_all(CountryInstance& country) {
	while (!country.get_armies().empty()) {
		disband_group(country.get_armies().back());
	}
	while (!country.get_navies().empty()) {
		disband_group(country.get_navies().back());
	}
}

void UnitInstanceManager::enter_combat(UnitInstanceGroup& group, const Date today) {
	stop_moving(group);
	group.combat_since = today;
}

void UnitInstanceManager::leave_combat(UnitInstanceGroup& group) {
	group.combat_since.reset();
}

fixed_point_t UnitInstanceManager::kill_soldiers(RegimentInstance& regiment, const fixed_point_t strength) {
	const fixed_point_t lost = std::min(regiment.get_strength(), strength);
	if (lost <= 0) {
		return 0;
	}
	regiment.change_strength(-lost);

	Pop* const pop = regiment.get_pop();
	if (pop != nullptr && regiment.get_max_strength() > 0) {
		CountryInstance const* const owner = pop->get_location().get_owner();
		const fixed_point_t protection = 1 + (
			owner != nullptr
				? owner->get_modifier_effect_value(*modifier_effect_cache.get_soldier_to_pop_loss()) : fixed_point_t::_0
		);
		const fixed_point_t dead = lost / regiment.get_max_strength() * military_defines.get_soldier_to_pop_damage()
			* military_defines.get_pop_size_per_regiment() / std::max(protection, fixed_point_t::_0_10);
		pop->lose_soldiers(pop_size_t(dead.round<int32_t>()));
	}
	return lost;
}

bool UnitInstanceManager::remove_weak_units(UnitInstanceGroup& group, const fixed_point_t min_strength) {
	memory::vector<std::reference_wrapper<UnitInstance>> weak_units;
	std::erase_if(group.units, [min_strength, &weak_units](UnitInstance& unit) -> bool {
		if (unit.get_strength() >= min_strength) {
			return false;
		}
		weak_units.emplace_back(unit);
		return true;
	});
	for (UnitInstance& unit : weak_units) {
		delete_unit(unit);
	}
	if (group.empty()) {
		remove_group(group);
		return false;
	}
	return true;
}

bool UnitInstanceManager::retreat(MapInstance& map_instance, ArmyInstance& army, const Date today) {
	CountryInstance const& country = army.get_country();
	const auto is_safe = [&country](ProvinceInstance const& province) -> bool {
		CountryInstance const* const controller = province.get_controller();
		return !province.province_definition.is_water() && controller != nullptr && !country.is_at_war_with(*controller)
			&& std::none_of(
				province.get_armies().begin(), province.get_armies().end(), [&country](ArmyInstance const& other) -> bool {
					return country.is_at_war_with(other.get_country());
				}
			);
	};

	// The number of provinces on the way counts, not how long it takes
	memory::vector<ProvinceInstance const*> open { &army.get_location() };
	ordered_map<ProvinceInstance const*, ProvinceInstance const*> previous;
	previous.emplace(open.front(), nullptr);
	ProvinceInstance const* destination = nullptr;
	for (size_t position = 0; position < open.size() && destination == nullptr; ++position) {
		ProvinceInstance const& province = *open[position];
		if (position > 0 && is_safe(province)) {
			destination = &province;
			break;
		}
		for (ProvinceDefinition::adjacency_t const& adjacency : province.province_definition.get_adjacencies()) {
			ProvinceInstance const* const next = map_instance.get_province_instance_by_index(adjacency.get_to().index);
			if (!previous.contains(next) && movement.can_step(map_instance, army, province, *next)) {
				previous.emplace(next, &province);
				open.push_back(next);
			}
		}
	}
	if (destination == nullptr) {
		return false;
	}

	stop_moving(army);
	for (ProvinceInstance const* step = destination; step != &army.get_location(); step = previous.at(step)) {
		army.path.insert(army.path.begin(), *map_instance.get_province_instance_by_index(step->index));
	}
	update_movement(map_instance, army, today);
	army.retreating = army.is_moving();
	return army.is_moving();
}

UnitInstanceGroup* UnitInstanceManager::get_group_of(CountryInstance const& country, unique_id_t group_id) {
	UnitInstanceGroup* const group = get_unit_instance_group_by_unique_id(group_id);
	return group != nullptr && group->country.get() == country ? group : nullptr;
}

UnitInstanceGroup* UnitInstanceManager::get_group_with_unit(CountryInstance& country, unique_id_t unit_id) {
	const auto find_in = [unit_id](auto const& groups) -> UnitInstanceGroup* {
		for (UnitInstanceGroup& group : groups) {
			for (UnitInstance const& unit : group.units) {
				if (unit.unique_id == unit_id) {
					return &group;
				}
			}
		}
		return nullptr;
	};
	UnitInstanceGroup* const army = find_in(country.get_unit_instance_groups<LAND>());
	return army != nullptr ? army : find_in(country.get_unit_instance_groups<NAVAL>());
}

bool UnitInstanceManager::move_group(
	MapInstance& map_instance, CountryInstance const& country, unique_id_t group_id, ProvinceInstance& destination,
	bool append, Date today
) {
	UnitInstanceGroup* const group = get_group_of(country, group_id);
	if (group == nullptr || group->is_retreating() || movement.get_speed(*group) <= 0) {
		return false;
	}
	const bool leaves_battle = group->is_in_combat();
	if (leaves_battle && (today - *group->combat_since).to_int() < BattleManager::MIN_DAYS_BEFORE_RETREAT) {
		return false;
	}

	append &= group->is_moving();
	ProvinceInstance const& start = append ? group->path.back() : group->location;
	if (start == destination) {
		const bool was_moving = group->is_moving() && !append;
		if (was_moving) {
			stop_moving(*group);
		}
		return was_moving;
	}

	memory::vector<std::reference_wrapper<ProvinceInstance>> path = movement.find_path(
		map_instance, *group, start, destination
	);
	if (path.empty()) {
		return false;
	}

	if (append) {
		group->path.insert(group->path.end(), path.begin(), path.end());
	} else {
		// Keep the distance already covered if the first step stays the same
		if (!group->is_moving() || group->path.front().get() != path.front().get()) {
			group->movement_progress = 0;
		}
		group->path = std::move(path);
	}
	update_movement(map_instance, *group, today);
	if (leaves_battle) {
		leave_combat(*group);
		group->retreating = group->is_moving();
	}
	return true;
}

bool UnitInstanceManager::split_group(CountryInstance const& country, unique_id_t group_id) {
	UnitInstanceGroup* const group = get_group_of(country, group_id);
	if (group == nullptr || group->get_unit_count() < 2 || !can_take_orders(*group)) {
		return false;
	}

	// Every second unit of each type leaves. Types with an odd number take turns in who keeps the extra unit.
	ordered_map<UnitType const*, bool> next_leaves;
	memory::vector<std::reference_wrapper<UnitInstance>> leaving;
	bool first_leaves = false;
	for (UnitInstance& unit : group->units) {
		if (next_leaves.emplace(&unit.unit_type, first_leaves).second) {
			first_leaves = !first_leaves;
		}
		bool& leaves = next_leaves.at(&unit.unit_type);
		if (leaves) {
			leaving.emplace_back(unit);
		}
		leaves = !leaves;
	}

	UnitInstanceGroup& new_group = create_group_beside(*group);
	for (UnitInstance& unit : leaving) {
		group->remove_unit(unit);
		new_group.add_unit(unit);
	}
	return true;
}

bool UnitInstanceManager::merge_groups(CountryInstance const& country, unique_id_t target_id, unique_id_t source_id) {
	UnitInstanceGroup* const target = get_group_of(country, target_id);
	UnitInstanceGroup* const source = get_group_of(country, source_id);
	if (
		target == nullptr || source == nullptr || target == source || target->branch != source->branch
		|| target->location.get() != source->location.get() || !can_take_orders(*target) || !can_take_orders(*source)
	) {
		return false;
	}

	for (UnitInstance& unit : source->units) {
		target->add_unit(unit);
	}
	source->units.clear();
	if (target->leader == nullptr) {
		LeaderInstance* const leader = source->leader;
		source->set_leader(nullptr);
		target->set_leader(leader);
	}
	remove_group(*source);
	return true;
}

bool UnitInstanceManager::transfer_unit(CountryInstance& country, unique_id_t unit_id, unique_id_t companion_id) {
	UnitInstance* const unit = get_unit_instance_by_unique_id(unit_id);
	UnitInstanceGroup* const source = get_group_with_unit(country, unit_id);
	if (unit == nullptr || source == nullptr || source->is_in_combat()) {
		return false;
	}

	UnitInstanceGroup* target;
	if (unit_id == companion_id) {
		if (source->get_unit_count() < 2) {
			return false;
		}
		target = &create_group_beside(*source);
	} else {
		target = get_group_with_unit(country, companion_id);
		if (
			target == nullptr || target == source || target->branch != source->branch
			|| target->location.get() != source->location.get() || !can_take_orders(*target)
		) {
			return false;
		}
	}

	source->remove_unit(*unit);
	target->add_unit(*unit);
	if (source->empty()) {
		remove_group(*source);
	}
	return true;
}

LeaderInstance* UnitInstanceManager::get_leader_instance_by_unique_id(unique_id_t unique_id) {
	const decltype(leader_instance_map)::const_iterator it = leader_instance_map.find(unique_id);

	if (it != leader_instance_map.end()) {
		return &it->second.get();
	} else {
		return nullptr;
	}
}

UnitInstance* UnitInstanceManager::get_unit_instance_by_unique_id(unique_id_t unique_id) {
	const decltype(unit_instance_map)::const_iterator it = unit_instance_map.find(unique_id);

	if (it != unit_instance_map.end()) {
		return &it->second.get();
	} else {
		return nullptr;
	}
}

UnitInstanceGroup* UnitInstanceManager::get_unit_instance_group_by_unique_id(unique_id_t unique_id) {
	const decltype(unit_instance_group_map)::const_iterator it = unit_instance_group_map.find(unique_id);

	if (it != unit_instance_group_map.end()) {
		return &it->second.get();
	} else {
		return nullptr;
	}
}

bool UnitInstanceManager::create_leader(
	CountryInstance& country,
	unit_branch_t branch,
	Date creation_date,
	std::string_view name,
	LeaderTrait const* personality,
	LeaderTrait const* background
) {
	const fixed_point_t leader_creation_cost = military_defines.get_leader_recruit_cost();
	if (country.get_leadership_point_stockpile() < leader_creation_cost) {
		spdlog::error_s(
			"Country \"{}\" does not have enough leadership points ({:.2}) to create a {} (cost: {:.2})",
			country,
			country.get_leadership_point_stockpile(),
			get_branched_leader_name(branch),
			leader_creation_cost
		);
		return false;
	}

	country.set_leadership_point_stockpile(country.get_leadership_point_stockpile() - leader_creation_cost);

	// TODO - replace with RNG
	static size_t item_selection_counter = 0;

	// Variable for storing a generated name if none is provided
	memory::string name_storage;
	if (name.empty()) {
		Culture const* culture = country.get_primary_culture();

		if (culture != nullptr) {
			std::string_view first_name, connector, last_name;

			if (!culture->get_first_names().empty()) {
				first_name = culture->get_first_names()[item_selection_counter++ % culture->get_first_names().size()];
			}

			if (!culture->get_last_names().empty()) {
				last_name = culture->get_last_names()[item_selection_counter++ % culture->get_last_names().size()];
			}

			if (!first_name.empty() && !last_name.empty()) {
				connector = " ";
			}

			name_storage = append_string_views(first_name, connector, last_name);
			name = name_storage;
		}
	}

	// TODO - use "noTrait" or "noPersonality" or "noBackground" if either is nullptr

	if (personality == nullptr && !leader_trait_manager.get_personality_traits().empty()) {
		personality = leader_trait_manager.get_personality_traits()[
			item_selection_counter++ % leader_trait_manager.get_personality_traits().size()
		];
	}

	if (background == nullptr && !leader_trait_manager.get_background_traits().empty()) {
		background = leader_trait_manager.get_background_traits()[
			item_selection_counter++ % leader_trait_manager.get_background_traits().size()
		];
	}

	// TODO - make starting prestige a random proportion of the maximum random prestige
	const fixed_point_t starting_prestige =
		military_defines.get_leader_max_random_prestige() * static_cast<int32_t>(item_selection_counter++ % 11) / 10;

	generate_leader(country, LeaderBase{
		name,
		branch,
		creation_date,
		personality,
		background,
		starting_prestige,
		{} // No picture, will be set up by generate_leader
	});

	return true;
}

bool UnitInstanceManager::assign_leader(CountryInstance const& country, unique_id_t leader_id, unique_id_t group_id) {
	LeaderInstance* const leader = get_leader_instance_by_unique_id(leader_id);
	if (leader == nullptr || leader->country != country) {
		return false;
	}
	if (group_id == unique_id_t { 0 }) {
		return leader->unit_instance_group != nullptr && leader->unit_instance_group->set_leader(nullptr);
	}
	UnitInstanceGroup* const group = get_group_of(country, group_id);
	return group != nullptr && group->branch == leader->branch && group->leader != leader && group->set_leader(leader);
}

template<unit_branch_t Branch>
void UnitInstanceManager::update_leaders(CountryInstance& country, const Date today) {
	const auto& groups = country.get_unit_instance_groups<Branch>();
	const auto& leaders = country.get_leaders<Branch>();

	// One a day at most
	const fixed_point_t cost = military_defines.get_leader_recruit_cost();
	if (
		(country.is_ai() || country.get_auto_create_leaders()) && leaders.size() < groups.size() && cost > 0
		&& country.get_leadership_point_stockpile() >= cost
	) {
		create_leader(country, Branch, today);
	}

	if (!country.is_ai() && !country.get_auto_assign_leaders()) {
		return;
	}

	memory::vector<LeaderInstance*> free_leaders;
	for (LeaderInstance& leader : leaders) {
		if (leader.unit_instance_group == nullptr && leader.can_be_used) {
			free_leaders.push_back(&leader);
		}
	}
	if (free_leaders.empty()) {
		return;
	}
	memory::vector<UnitInstanceGroup*> groups_without_leader;
	for (UnitInstanceGroup& group : groups) {
		if (group.leader == nullptr) {
			groups_without_leader.push_back(&group);
		}
	}

	// The most famous leaders get the biggest groups
	std::stable_sort(
		free_leaders.begin(), free_leaders.end(), [](LeaderInstance const* left, LeaderInstance const* right) -> bool {
			return left->get_prestige() > right->get_prestige();
		}
	);
	std::stable_sort(
		groups_without_leader.begin(), groups_without_leader.end(),
		[](UnitInstanceGroup const* left, UnitInstanceGroup const* right) -> bool {
			return left->get_unit_count() > right->get_unit_count();
		}
	);
	for (size_t index = 0; index < std::min(free_leaders.size(), groups_without_leader.size()); ++index) {
		groups_without_leader[index]->set_leader(free_leaders[index]);
	}
}

void UnitInstanceManager::update_leaders(CountryInstance& country, const Date today) {
	update_leaders<unit_branch_t::LAND>(country, today);
	update_leaders<unit_branch_t::NAVAL>(country, today);
}
