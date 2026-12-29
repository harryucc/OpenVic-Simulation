#pragma once

#include <cstdint>
#include <optional>

#include "openvic-simulation/core/memory/Colony.hpp"
#include "openvic-simulation/core/object/Date.hpp"
#include "openvic-simulation/core/object/FixedPoint.hpp"
#include "openvic-simulation/economy/ConstructionProject.hpp"
#include "openvic-simulation/military/UnitType.hpp"
#include "openvic-simulation/population/PopIdInProvince.hpp"
#include "openvic-simulation/types/UniqueId.hpp"
#include "openvic-simulation/utility/Getters.hpp"

namespace OpenVic {
	struct BuildingInstance;
	struct CountryInstance;
	struct Pop;
	struct ProvinceInstance;
	struct UnitInstanceManager;

	// Why a country can't raise a unit in a province
	enum struct recruitment_obstacle_t : uint8_t {
		NONE,
		NOT_UNLOCKED,
		NOT_OWNED,
		OCCUPIED,
		NO_SOLDIERS, // no pop which is allowed to serve in this unit type has room for another regiment
		NO_PORT,
		PORT_TOO_SMALL,
		COLONIAL_PORT, // the ship type can't be built in colonies
		PORT_BUSY // as many ships of this type are being built there as the port allows
	};

	// A regiment or ship on its way: first the goods are gathered, then the build time passes.
	struct UnitRecruitment {
		friend struct RecruitmentManager;

	private:
		ConstructionProject PROPERTY(project);
		std::optional<Date> PROPERTY(start_date); // not set while the goods are being gathered
		std::optional<Date> PROPERTY(end_date);

	public:
		const unique_id_t unique_id;
		UnitType const& unit_type;
		CountryInstance& country;
		ProvinceInstance& province;
		Pop* const pop; // nullptr for ships

		UnitRecruitment(
			unique_id_t new_unique_id, UnitType const& new_unit_type, CountryInstance& new_country,
			ProvinceInstance& new_province, Pop* new_pop
		);

		constexpr bool is_gathering_goods() const {
			return !start_date.has_value();
		}
		// Of the goods while they are gathered and otherwise of the build time, in the range [0, 1]
		fixed_point_t get_progress(Date today) const;
	};

	struct RecruitmentManager {
	private:
		UnitInstanceManager& unit_instance_manager;
		unique_id_t last_unique_id = 0;
		// Countries keep the address of the project
		memory::colony<UnitRecruitment> PROPERTY(recruitments);

		void start(UnitType const& unit_type, CountryInstance& country, ProvinceInstance& province, Pop* pop);
		// Gives back the place in the pop
		void stop(UnitRecruitment& recruitment);

	public:
		RecruitmentManager(UnitInstanceManager& new_unit_instance_manager);

		// How many more regiments of this type the soldiers of the province could form
		static size_t get_available_regiments(
			CountryInstance const& country, RegimentType const& regiment_type, ProvinceInstance const& province
		);
		static Timespan get_build_time(CountryInstance const& country, UnitType const& unit_type);

		recruitment_obstacle_t get_obstacle(
			CountryInstance const& country, RegimentType const& regiment_type, ProvinceInstance const& province
		) const;
		recruitment_obstacle_t get_obstacle(
			CountryInstance const& country, ShipType const& ship_type, ProvinceInstance const& province
		) const;

		// These return whether anything changed

		// Without a pop id the pop is chosen, keeping those with more rights for the unit types which need them
		bool recruit_regiment(
			CountryInstance& country, RegimentType const& regiment_type, ProvinceInstance& province, pop_id_in_province_t pop_id
		);
		bool build_ship(CountryInstance& country, ShipType const& ship_type, ProvinceInstance& province);
		// Goods which were already gathered are lost
		bool cancel(CountryInstance const& country, unique_id_t recruitment_id);

		void tick(Date today);
	};
}
