#pragma once

#include <optional>
#include <functional>
#include <string_view>

#include "openvic-simulation/core/memory/Colony.hpp"
#include "openvic-simulation/core/object/Date.hpp"
#include "openvic-simulation/core/object/FixedPoint.hpp"
#include "openvic-simulation/military/Leader.hpp"
#include "openvic-simulation/military/UnitInstance.hpp"
#include "openvic-simulation/military/UnitMovement.hpp"
#include "openvic-simulation/military/UnitType.hpp"
#include "openvic-simulation/types/UnitBranchType.hpp"
#include "openvic-simulation/utility/Getters.hpp"

#include "openvic-simulation/military/UnitBranchedGetterMacro.hpp" //below other imports that undef the macros

namespace OpenVic {
	struct ProvinceInstance;
	struct CountryInstance;
	struct MapInstance;

	struct UnitInstanceGroup {
		friend struct UnitInstanceManager;

	private:
		memory::string PROPERTY(name);
		memory::vector<std::reference_wrapper<UnitInstance>> SPAN_PROPERTY(units);
		LeaderInstance* PROPERTY_PTR(leader, nullptr);
		std::reference_wrapper<ProvinceInstance> PROPERTY(location);
		std::reference_wrapper<CountryInstance> PROPERTY(country);

		fixed_point_t PROPERTY(total_organisation);
		fixed_point_t PROPERTY(total_max_organisation);
		fixed_point_t PROPERTY(total_strength);
		fixed_point_t PROPERTY(total_max_strength);

		// Movement attributes
		// Ordered list of provinces making up the path the unit is trying to move along,
		// the front province should always be adjacent to the unit's current location.
		memory::vector<std::reference_wrapper<ProvinceInstance>> SPAN_PROPERTY(path);
		// Measured in distance travelled, increases each day by unit speed (after modifiers have been applied) until
		// it reaches the required distance/movement cost to move to the next province in the path.
		fixed_point_t PROPERTY(movement_progress);
		// The movement cost of the next province in the path, 0 if not moving
		fixed_point_t PROPERTY(movement_required);
		// When the group is expected at the end of its path, unset if not moving
		Date PROPERTY(movement_arrival_date);
		// When the group came to its location
		Date PROPERTY(arrival_date);
		// Only set while the group is in a battle
		std::optional<Date> PROPERTY(combat_since);
		// On the way out of a lost battle. Takes no orders and can't fight until it has arrived.
		bool PROPERTY_CUSTOM_PREFIX(retreating, is, false);

	protected:
		UnitInstanceGroup(
			unique_id_t new_unique_id,
			unit_branch_t new_branch,
			std::string_view new_name,
			CountryInstance& new_country,
			ProvinceInstance& new_location
		);

		void update_gamestate();
		void tick();

	public:
		const unique_id_t unique_id;
		const unit_branch_t branch;

		UnitInstanceGroup(UnitInstanceGroup&&) = default;
		UnitInstanceGroup(UnitInstanceGroup const&) = delete;

		size_t get_unit_count() const;
		bool empty() const;
		size_t get_unit_category_count(UnitType::unit_category_t unit_category) const;
		UnitType const* get_display_unit_type() const;

		bool add_unit(UnitInstance& unit);
		bool remove_unit(UnitInstance const& unit);

		void set_name(std::string_view new_name);
		bool set_location(ProvinceInstance& new_location);
		bool set_country(CountryInstance& new_country);
		bool set_leader(LeaderInstance* new_leader);

		fixed_point_t get_organisation_proportion() const;
		fixed_point_t get_strength_proportion() const;

		fixed_point_t get_average_organisation() const;
		fixed_point_t get_average_max_organisation() const;

		bool is_moving() const;
		// The end of the current path, nullptr if not moving
		ProvinceInstance const* get_movement_destination_province() const;

		bool is_in_combat() const;

		constexpr bool operator==(UnitInstanceGroup const& rhs) const {
			return unique_id == rhs.unique_id;
		}
	};

	template<>
	struct UnitInstanceGroupBranched<unit_branch_t::LAND> : UnitInstanceGroup {
		using dig_in_level_t = uint8_t;

	private:
		NavyInstance* PROPERTY_PTR(transport_navy, nullptr);
		dig_in_level_t PROPERTY(dig_in_level, 0);
		Timespan dig_in_time; // Since the last level

		bool PROPERTY_RW_CUSTOM_NAME(exiled, is_exiled, set_is_exiled, false);

	public:
		UnitInstanceGroupBranched(
			unique_id_t new_unique_id,
			std::string_view new_name,
			CountryInstance& new_country,
			ProvinceInstance& new_location
		);
		UnitInstanceGroupBranched(UnitInstanceGroupBranched&&) = default;

		void update_gamestate();
		// Digs in while the army stands still
		void tick(MilitaryDefines const& military_defines);
		void lose_dig_in_level();

		// TODO - do these work fine when units is empty?
		std::span<const std::reference_wrapper<RegimentInstance>> get_regiment_instances() {
			return { reinterpret_cast<std::reference_wrapper<RegimentInstance> const*>(get_units().data()), get_units().size() };
		}
		std::span<const std::reference_wrapper<const RegimentInstance>> get_regiment_instances() const {
			return { reinterpret_cast<std::reference_wrapper<const RegimentInstance> const*>(get_units().data()), get_units().size() };
		}
	};

	template<>
	struct UnitInstanceGroupBranched<unit_branch_t::NAVAL> : UnitInstanceGroup {
	private:
		memory::vector<std::reference_wrapper<ArmyInstance>> SPAN_PROPERTY(carried_armies);

	public:
		UnitInstanceGroupBranched(
			unique_id_t new_unique_id,
			std::string_view new_name,
			CountryInstance& new_country,
			ProvinceInstance& new_location
		);
		UnitInstanceGroupBranched(UnitInstanceGroupBranched&&) = default;

		void update_gamestate();
		void tick();

		std::span<const std::reference_wrapper<ShipInstance>> get_ship_instances() {
			return { reinterpret_cast<std::reference_wrapper<ShipInstance> const*>(get_units().data()), get_units().size() };
		}
		std::span<const std::reference_wrapper<const ShipInstance>> get_ship_instances() const {
			return { reinterpret_cast<std::reference_wrapper<const ShipInstance> const*>(get_units().data()), get_units().size() };
		}

		fixed_point_t get_total_consumed_supply() const;
	};

	template<unit_branch_t>
	struct UnitDeployment;

	template<unit_branch_t>
	struct UnitDeploymentGroup;

	struct MapInstance;
	struct BuildingTypeManager;
	struct Deployment;
	struct CultureManager;
	struct LeaderTraitManager;
	struct MilitaryDefines;
	struct ModifierEffectCache;
	struct Pop;

	struct UnitInstanceManager {
	private:
		// Used for leader pictures and names
		CultureManager const& culture_manager;
		LeaderTraitManager const& leader_trait_manager;
		MilitaryDefines const& military_defines;
		ModifierEffectCache const& modifier_effect_cache;
		const UnitMovement PROPERTY(movement);

		// TODO - use single counter or separate for leaders vs units vs unit groups? (even separate for branches?)
		// Starts at 1, so ID 0 represents an invalid value
		unique_id_t unique_id_counter = 1;

		// TODO - maps from unique_ids to leader/unit/unit group pointers (one big map or multiple maps?)

		memory::colony<LeaderInstance> PROPERTY(leaders);
		ordered_map<unique_id_t, std::reference_wrapper<LeaderInstance>> PROPERTY(leader_instance_map);

		memory::colony<RegimentInstance> PROPERTY(regiments);
		memory::colony<ShipInstance> PROPERTY(ships);
		ordered_map<unique_id_t, std::reference_wrapper<UnitInstance>> PROPERTY(unit_instance_map);

		OV_UNIT_BRANCHED_GETTER(get_unit_instances, regiments, ships);

		memory::colony<ArmyInstance> PROPERTY(armies);
		memory::colony<NavyInstance> PROPERTY(navies);
		ordered_map<unique_id_t, std::reference_wrapper<UnitInstanceGroup>> PROPERTY(unit_instance_group_map);

		OV_UNIT_BRANCHED_GETTER(get_unit_instance_groups, armies, navies);

		Pop* recruit_pop_in(ProvinceInstance& province, const bool is_rebel) const;
		template<unit_branch_t Branch>
		UnitInstanceBranched<Branch>& generate_unit_instance(
			UnitDeployment<Branch> const& unit_deployment,
			MapInstance& map_instance,
			const bool is_rebel
		);
		template<unit_branch_t Branch>
		bool generate_unit_instance_group(
			MapInstance& map_instance, CountryInstance& country, UnitDeploymentGroup<Branch> const& unit_deployment_group
		);
		template<typename T>
		void generate_leader(CountryInstance& country, T&& leader_base);
		template<unit_branch_t Branch>
		void update_leaders(CountryInstance& country, Date today);

		void stop_moving(UnitInstanceGroup& group);
		// Updates the cost of the next step and the arrival date
		void update_movement(MapInstance const& map_instance, UnitInstanceGroup& group, Date today);
		void tick_movement(MapInstance& map_instance, UnitInstanceGroup& group, Date today);

		UnitInstanceGroup& create_group(CountryInstance& country, unit_branch_t branch, ProvinceInstance& location);
		// Creates a group without units where the given group is
		UnitInstanceGroup& create_group_beside(UnitInstanceGroup const& group);
		void remove_group(UnitInstanceGroup& group);
		// The unit must not be in a group any more
		void delete_unit(UnitInstance& unit);
		bool can_take_orders(UnitInstanceGroup const& group) const;
		void recover_organisation(UnitInstanceGroup& group);
		// Every month: new men and what technology does to the maximum organisation
		void reinforce(UnitInstanceGroup& group);
		// nullptr if there is no such group or it belongs to another country
		UnitInstanceGroup* get_group_of(CountryInstance const& country, unique_id_t group_id);
		UnitInstanceGroup* get_group_with_unit(CountryInstance& country, unique_id_t unit_id);

	public:
		UnitInstanceManager(
			CultureManager const& new_culture_manager,
			LeaderTraitManager const& new_leader_trait_manager,
			MilitaryDefines const& new_military_defines,
			BuildingTypeManager const& new_building_type_manager,
			ModifierEffectCache const& new_modifier_effect_cache
		);

		bool generate_deployment(MapInstance& map_instance, CountryInstance& country, Deployment const& deployment);

		void update_gamestate();
		void tick(MapInstance& map_instance, Date today);

		// Orders for a country's armies and navies. They return whether anything changed, orders for groups or units of
		// other countries and orders that can't be carried out are ignored.

		// Go to the destination, or stop if the group is already there. With append the group first finishes its current path.
		bool move_group(
			MapInstance& map_instance, CountryInstance const& country, unique_id_t group_id, ProvinceInstance& destination,
			bool append, Date today
		);
		// Moves half of each unit type into a new group
		bool split_group(CountryInstance const& country, unique_id_t group_id);
		// Moves all units of source into target, which must be in the same province
		bool merge_groups(CountryInstance const& country, unique_id_t target_id, unique_id_t source_id);
		// Moves a unit into the group which another unit is in, or into a new group if both are the same unit
		bool transfer_unit(CountryInstance& country, unique_id_t unit_id, unique_id_t companion_id);

		// Creates a unit in a group of its own. The pop is only for regiments and must already have counted the new one
		UnitInstanceGroup& add_new_unit(
			CountryInstance& country, UnitType const& unit_type, ProvinceInstance& location, Pop* pop
		);

		// For countries which stop existing
		void disband_all(CountryInstance& country);
		void disband_group(UnitInstanceGroup& group);

		// For battles

		void enter_combat(UnitInstanceGroup& group, Date today);
		void leave_combat(UnitInstanceGroup& group);
		// Also takes the dead from the pop. Returns the strength which was really lost
		fixed_point_t kill_soldiers(RegimentInstance& regiment, fixed_point_t strength);
		// Returns whether anything is left of the group, which is removed otherwise
		bool remove_weak_units(UnitInstanceGroup& group, fixed_point_t min_strength);
		// Sends the army to the closest friendly province without enemies, returns false if there is none
		bool retreat(MapInstance& map_instance, ArmyInstance& army, Date today);

		LeaderInstance* get_leader_instance_by_unique_id(unique_id_t unique_id);
		UnitInstance* get_unit_instance_by_unique_id(unique_id_t unique_id);
		UnitInstanceGroup* get_unit_instance_group_by_unique_id(unique_id_t unique_id);

		// Creates a new leader of the specified branch and adds it to the specified country. The leader's name and traits
		// can be specified, but if they are not, the leader will be generated with a random name and traits. The country's
		// leadership points will be checked and, if there are enough, have the leader creation cost subtracted from them.
		// If the country does not have enough leadership points, the function will return false and no leader will be created.
		bool create_leader(
			CountryInstance& country,
			unit_branch_t branch,
			Date creation_date,
			std::string_view name = {},
			LeaderTrait const* personality = nullptr,
			LeaderTrait const* background = nullptr
		);
		// Puts the leader in charge of the group, or of none with group id 0. The group's previous leader becomes free.
		// Returns whether anything changed, leaders and groups of other countries or of the wrong branch are ignored.
		bool assign_leader(CountryInstance const& country, unique_id_t leader_id, unique_id_t group_id);
		// Creates leaders and gives them to groups without one, if the country wants that to happen by itself
		void update_leaders(CountryInstance& country, Date today);
	};
}
