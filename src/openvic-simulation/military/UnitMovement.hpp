#pragma once

#include "openvic-simulation/core/memory/Vector.hpp"
#include "openvic-simulation/core/object/FixedPoint.hpp"
#include "openvic-simulation/map/ProvinceDefinition.hpp"

namespace OpenVic {
	struct BuildingTypeManager;
	struct MapInstance;
	struct MilitaryDefines;
	struct ModifierEffectCache;
	struct ProvinceInstance;
	struct UnitInstanceGroup;

	// The rules for where armies and navies can go and how long it takes them. Distances are in kilometres.
	struct UnitMovement {
	private:
		BuildingTypeManager const& building_type_manager;
		MilitaryDefines const& military_defines;
		ModifierEffectCache const& modifier_effect_cache;

		bool has_usable_port(ProvinceInstance const& province) const;
		// Whether the adjacency can be crossed at all, ignoring who owns the provinces
		bool is_passable(
			MapInstance const& map_instance, UnitInstanceGroup const& group, ProvinceInstance const& from,
			ProvinceDefinition::adjacency_t const& adjacency
		) const;
		fixed_point_t get_cost(
			MapInstance const& map_instance, UnitInstanceGroup const& group, ProvinceDefinition::adjacency_t const& adjacency
		) const;

	public:
		UnitMovement(
			BuildingTypeManager const& new_building_type_manager,
			MilitaryDefines const& new_military_defines,
			ModifierEffectCache const& new_modifier_effect_cache
		);

		// Kilometres per day, 0 if the group can't move
		fixed_point_t get_speed(UnitInstanceGroup const& group) const;

		// Whether the group is allowed to stay in the province, which depends on its owner and controller
		bool has_access(UnitInstanceGroup const& group, ProvinceInstance const& province) const;

		// Whether the group can take one step between the two provinces. Groups without access to where they are, for example
		// after a peace, can cross other countries to get home.
		bool can_step(
			MapInstance const& map_instance, UnitInstanceGroup const& group, ProvinceInstance const& from,
			ProvinceInstance const& to
		) const;

		// The effort needed to go from one province to an adjacent one, 0 if they aren't adjacent
		fixed_point_t get_step_cost(
			MapInstance const& map_instance, UnitInstanceGroup const& group, ProvinceInstance const& from,
			ProvinceInstance const& to
		) const;

		// The quickest route, without the starting province. Empty if there is none, or if from and to are the same.
		memory::vector<std::reference_wrapper<ProvinceInstance>> find_path(
			MapInstance& map_instance, UnitInstanceGroup const& group, ProvinceInstance const& from,
			ProvinceInstance const& to
		) const;
	};
}
