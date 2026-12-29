#include "UnitMovement.hpp"

#include <algorithm>
#include <functional>
#include <optional>
#include <queue>
#include <utility>

#include "openvic-simulation/country/CountryInstance.hpp"
#include "openvic-simulation/defines/MilitaryDefines.hpp"
#include "openvic-simulation/economy/BuildingType.hpp"
#include "openvic-simulation/map/MapDefinition.hpp"
#include "openvic-simulation/map/MapInstance.hpp"
#include "openvic-simulation/map/ProvinceInstance.hpp"
#include "openvic-simulation/map/TerrainType.hpp"
#include "openvic-simulation/military/LeaderTrait.hpp"
#include "openvic-simulation/military/UnitInstanceGroup.hpp"
#include "openvic-simulation/modifier/ModifierEffectCache.hpp"

using namespace OpenVic;

using enum unit_branch_t;
using adjacency_t = ProvinceDefinition::adjacency_t;

// The map wraps around the equator, so its width gives the size of a pixel
static constexpr int32_t EQUATOR_LENGTH_KM = 40075;
static constexpr int32_t HOURS_PER_DAY = 24;

UnitMovement::UnitMovement(
	BuildingTypeManager const& new_building_type_manager,
	MilitaryDefines const& new_military_defines,
	ModifierEffectCache const& new_modifier_effect_cache
) : building_type_manager { new_building_type_manager },
	military_defines { new_military_defines },
	modifier_effect_cache { new_modifier_effect_cache } {}

bool UnitMovement::has_usable_port(ProvinceInstance const& province) const {
	if (!province.province_definition.has_port()) {
		return false;
	}
	BuildingType const* const port = building_type_manager.get_port_building_type();
	for (BuildingInstance const& building : province.get_buildings()) {
		if (&building.building_type == port) {
			return building.get_level() > building_level_t(0);
		}
	}
	return false;
}

bool UnitMovement::is_passable(
	MapInstance const& map_instance, UnitInstanceGroup const& group, ProvinceInstance const& from,
	adjacency_t const& adjacency
) const {
	using type_t = adjacency_t::type_t;

	if (group.branch == LAND) {
		return adjacency.get_type() == type_t::LAND || adjacency.get_type() == type_t::STRAIT;
	}

	switch (adjacency.get_type()) {
	case type_t::WATER:
		return true;
	case type_t::CANAL:
		return map_instance.is_canal_enabled(adjacency.get_data());
	case type_t::COASTAL: {
		// A port opens onto one sea province only
		ProvinceDefinition const& from_definition = from.province_definition;
		ProvinceDefinition const& to_definition = adjacency.get_to();
		if (from_definition.is_water()) {
			ProvinceInstance const* const to = map_instance.get_province_instance_by_index(to_definition.index);
			return to != nullptr && has_usable_port(*to) && to_definition.get_port_adjacent_province() == &from_definition;
		}
		return from_definition.get_port_adjacent_province() == &to_definition;
	}
	default:
		return false;
	}
}

fixed_point_t UnitMovement::get_speed(UnitInstanceGroup const& group) const {
	CountryInstance const& country = group.get_country();
	const bool is_land = group.branch == LAND;
	ModifierEffectCache::unit_type_effects_t const& base_effects = is_land
		? static_cast<ModifierEffectCache::unit_type_effects_t const&>(modifier_effect_cache.get_army_base_effects())
		: modifier_effect_cache.get_navy_base_effects();
	const auto get_country_bonus = [&country](ModifierEffect const* effect) -> fixed_point_t {
		return effect != nullptr ? country.get_modifier_effect_value(*effect) : fixed_point_t::_0;
	};

	// As slow as the slowest unit
	std::optional<fixed_point_t> slowest;
	for (UnitInstance const& unit : group.get_units()) {
		ModifierEffectCache::unit_type_effects_t const& type_effects = is_land
			? static_cast<ModifierEffectCache::unit_type_effects_t const&>(
				modifier_effect_cache.get_regiment_type_effects()[static_cast<RegimentType const&>(unit.unit_type).index]
			)
			: modifier_effect_cache.get_ship_type_effects()[static_cast<ShipType const&>(unit.unit_type).index];
		const fixed_point_t speed = unit.unit_type.maximum_speed + get_country_bonus(type_effects.get_maximum_speed());
		if (!slowest.has_value() || speed < *slowest) {
			slowest = speed;
		}
	}
	if (!slowest.has_value()) {
		return 0;
	}

	fixed_point_t leader_bonus = 0;
	if (LeaderInstance const* const leader = group.get_leader(); leader != nullptr) {
		for (LeaderTrait const* const trait : { leader->get_personality(), leader->get_background() }) {
			if (trait != nullptr) {
				leader_bonus += trait->get_effect(*modifier_effect_cache.get_speed());
			}
		}
	}

	return std::max(
		fixed_point_t::_0,
		(*slowest + get_country_bonus(base_effects.get_maximum_speed())) * HOURS_PER_DAY
			* (is_land ? military_defines.get_land_speed_modifier() : military_defines.get_naval_speed_modifier())
			* (fixed_point_t::_1 + leader_bonus)
	);
}

bool UnitMovement::has_access(UnitInstanceGroup const& group, ProvinceInstance const& province) const {
	if (province.province_definition.is_water()) {
		return group.branch == NAVAL;
	}

	CountryInstance const& country = group.get_country();
	CountryInstance const* const owner = province.get_owner();
	CountryInstance const* const controller = province.get_controller();

	if (group.branch == NAVAL) {
		// Ships can only dock where a friend holds the port
		return controller != nullptr && country.can_navy_units_enter(*controller);
	}

	return owner == nullptr || country.can_army_units_enter(*owner)
		|| (controller != nullptr && controller != owner && country.can_army_units_enter(*controller));
}

bool UnitMovement::can_step(
	MapInstance const& map_instance, UnitInstanceGroup const& group, ProvinceInstance const& from, ProvinceInstance const& to
) const {
	adjacency_t const* const adjacency = from.province_definition.get_adjacency_to(to.province_definition);
	return adjacency != nullptr && is_passable(map_instance, group, from, *adjacency)
		&& (has_access(group, to) || !has_access(group, from));
}

fixed_point_t UnitMovement::get_cost(
	MapInstance const& map_instance, UnitInstanceGroup const& group, adjacency_t const& adjacency
) const {
	const int32_t map_width = static_cast<MapDefinition const&>(map_instance).get_width();
	fixed_point_t cost = adjacency.get_distance();
	if (map_width > 0) {
		cost = cost * EQUATOR_LENGTH_KM / map_width;
	}

	ProvinceInstance const* const to = map_instance.get_province_instance_by_index(adjacency.get_to().index);
	if (group.branch == LAND && to != nullptr) {
		if (to->get_terrain_type() != nullptr) {
			cost *= to->get_terrain_type()->get_movement_cost();
		}
		cost *= std::max(
			fixed_point_t::_0,
			fixed_point_t::_1 + to->get_modifier_effect_value(*modifier_effect_cache.get_movement_cost_percentage_change())
		);

		BuildingType const* const railroad = building_type_manager.get_infrastructure_building_type();
		for (BuildingInstance const& building : to->get_buildings()) {
			if (&building.building_type == railroad) {
				cost /= fixed_point_t::_1
					+ railroad->infrastructure * static_cast<int32_t>(type_safe::get(building.get_level()));
			}
		}
	}

	// A step always takes some effort, so routes through free provinces can't be endless
	return std::max(cost, fixed_point_t::_1);
}

fixed_point_t UnitMovement::get_step_cost(
	MapInstance const& map_instance, UnitInstanceGroup const& group, ProvinceInstance const& from, ProvinceInstance const& to
) const {
	adjacency_t const* const adjacency = from.province_definition.get_adjacency_to(to.province_definition);
	return adjacency != nullptr ? get_cost(map_instance, group, *adjacency) : fixed_point_t::_0;
}

memory::vector<std::reference_wrapper<ProvinceInstance>> UnitMovement::find_path(
	MapInstance& map_instance, UnitInstanceGroup const& group, ProvinceInstance const& from, ProvinceInstance const& to
) const {
	memory::vector<std::reference_wrapper<ProvinceInstance>> path;
	if (from == to || !has_access(group, to)) {
		return path;
	}

	// Dijkstra's algorithm, as the path maps don't know about terrain, railroads or impassable borders
	struct node_t {
		std::optional<fixed_point_t> cost;
		ProvinceInstance const* previous = nullptr;
		bool done = false;
	};
	const auto get_position = [](ProvinceInstance const& province) -> size_t {
		return type_safe::get(province.index);
	};
	memory::vector<node_t> nodes(map_instance.get_province_instances().size());

	// Ordered by cost, then by province so routes are the same on every computer
	using entry_t = std::pair<fixed_point_t, size_t>;
	std::priority_queue<entry_t, memory::vector<entry_t>, std::greater<entry_t>> open;

	nodes[get_position(from)].cost = fixed_point_t::_0;
	open.emplace(fixed_point_t::_0, get_position(from));

	while (!open.empty()) {
		const size_t position = open.top().second;
		open.pop();
		node_t& node = nodes[position];
		if (node.done) {
			continue;
		}
		node.done = true;
		if (position == get_position(to)) {
			break;
		}

		ProvinceInstance const& province = *map_instance.get_province_instance_by_index(
			province_index_t(static_cast<uint32_t>(position))
		);
		const bool can_leave_only = !has_access(group, province);

		for (adjacency_t const& adjacency : province.province_definition.get_adjacencies()) {
			ProvinceInstance const& next = *map_instance.get_province_instance_by_index(adjacency.get_to().index);
			node_t& next_node = nodes[get_position(next)];
			if (
				next_node.done || !is_passable(map_instance, group, province, adjacency)
				|| !(can_leave_only || has_access(group, next))
			) {
				continue;
			}
			const fixed_point_t cost = *node.cost + get_cost(map_instance, group, adjacency);
			if (!next_node.cost.has_value() || cost < *next_node.cost) {
				next_node.cost = cost;
				next_node.previous = &province;
				open.emplace(cost, get_position(next));
			}
		}
	}

	if (!nodes[get_position(to)].done) {
		return path;
	}
	for (ProvinceInstance const* step = &to; step != &from; step = nodes[get_position(*step)].previous) {
		path.emplace_back(*map_instance.get_province_instance_by_index(step->index));
	}
	std::reverse(path.begin(), path.end());
	return path;
}
