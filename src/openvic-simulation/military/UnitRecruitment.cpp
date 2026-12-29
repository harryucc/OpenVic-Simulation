#include "UnitRecruitment.hpp"

#include <algorithm>

#include "openvic-simulation/country/CountryInstance.hpp"
#include "openvic-simulation/economy/BuildingInstance.hpp"
#include "openvic-simulation/economy/BuildingType.hpp"
#include "openvic-simulation/map/ProvinceInstance.hpp"
#include "openvic-simulation/military/UnitInstanceGroup.hpp"
#include "openvic-simulation/population/Pop.hpp"
#include "openvic-simulation/population/PopType.hpp"

using namespace OpenVic;

UnitRecruitment::UnitRecruitment(
	unique_id_t new_unique_id, UnitType const& new_unit_type, CountryInstance& new_country, ProvinceInstance& new_province,
	Pop* new_pop
) : unique_id { new_unique_id },
	unit_type { new_unit_type },
	country { new_country },
	province { new_province },
	pop { new_pop } {}

fixed_point_t UnitRecruitment::get_progress(const Date today) const {
	if (is_gathering_goods()) {
		return project.get_gathered_proportion();
	}
	if (*end_date <= *start_date) {
		return 1;
	}
	return std::min(
		fixed_point_t { static_cast<int32_t>((today - *start_date).to_int()) }
			/ static_cast<int32_t>((*end_date - *start_date).to_int()),
		fixed_point_t::_1
	);
}

RecruitmentManager::RecruitmentManager(UnitInstanceManager& new_unit_instance_manager)
	: unit_instance_manager { new_unit_instance_manager } {}

static size_t get_free_regiments(Pop const& pop, RegimentType const& regiment_type) {
	return pop.get_type().can_be_recruited && pop.get_rebel_type() == nullptr
		&& Pop::is_culture_status_allowed(regiment_type.allowed_cultures, pop.get_culture_status())
		&& pop.get_max_supported_regiments() > pop.get_regiment_count()
		? pop.get_max_supported_regiments() - pop.get_regiment_count()
		: 0;
}

size_t RecruitmentManager::get_available_regiments(
	CountryInstance const& country, RegimentType const& regiment_type, ProvinceInstance const& province
) {
	if (province.get_owner() != &country) {
		return 0;
	}
	size_t regiments = 0;
	for (Pop const& pop : province.get_pops()) {
		regiments += get_free_regiments(pop, regiment_type);
	}
	return regiments;
}

Timespan RecruitmentManager::get_build_time(CountryInstance const& country, UnitType const& unit_type) {
	const fixed_point_t days = fixed_point_t { static_cast<int32_t>(unit_type.build_time.to_int()) }
		* std::max(country.get_recruit_time(), fixed_point_t::_0);
	return Timespan(days.ceil<int64_t>());
}

static recruitment_obstacle_t get_general_obstacle(
	CountryInstance const& country, UnitType const& unit_type, ProvinceInstance const& province
) {
	using enum recruitment_obstacle_t;

	if (!country.is_unit_type_unlocked(unit_type)) {
		return NOT_UNLOCKED;
	}
	if (province.get_owner() != &country) {
		return NOT_OWNED;
	}
	return province.get_controller() == &country ? NONE : OCCUPIED;
}

recruitment_obstacle_t RecruitmentManager::get_obstacle(
	CountryInstance const& country, RegimentType const& regiment_type, ProvinceInstance const& province
) const {
	using enum recruitment_obstacle_t;

	const recruitment_obstacle_t obstacle = get_general_obstacle(country, regiment_type, province);
	if (obstacle != NONE) {
		return obstacle;
	}
	return get_available_regiments(country, regiment_type, province) > 0 ? NONE : NO_SOLDIERS;
}

recruitment_obstacle_t RecruitmentManager::get_obstacle(
	CountryInstance const& country, ShipType const& ship_type, ProvinceInstance const& province
) const {
	using enum recruitment_obstacle_t;

	const recruitment_obstacle_t obstacle = get_general_obstacle(country, ship_type, province);
	if (obstacle != NONE) {
		return obstacle;
	}

	int64_t port_level = 0;
	if (province.province_definition.has_port()) {
		for (BuildingInstance const& building : province.get_buildings()) {
			if (building.building_type.naval_capacity > 0) {
				port_level = std::max<int64_t>(port_level, type_safe::get(building.get_level()));
			}
		}
	}
	if (port_level <= 0) {
		return NO_PORT;
	}
	if (port_level < static_cast<int64_t>(ship_type.min_port_level)) {
		return PORT_TOO_SMALL;
	}
	if (!ship_type.can_build_overseas && province.is_colonial_province()) {
		return COLONIAL_PORT;
	}
	if (ship_type.limit_per_port > 0) {
		const auto being_built = std::count_if(
			recruitments.begin(), recruitments.end(), [&ship_type, &province](UnitRecruitment const& recruitment) -> bool {
				return &recruitment.unit_type == &ship_type && &recruitment.province == &province;
			}
		);
		if (being_built >= ship_type.limit_per_port) {
			return PORT_BUSY;
		}
	}
	return NONE;
}

void RecruitmentManager::start(
	UnitType const& unit_type, CountryInstance& country, ProvinceInstance& province, Pop* pop
) {
	UnitRecruitment& recruitment = *recruitments.emplace(++last_unique_id, unit_type, country, province, pop);
	recruitment.project.start(country, country.get_unit_goods_cost(unit_type));
	country.add_construction_project(recruitment.project);
}

void RecruitmentManager::stop(UnitRecruitment& recruitment) {
	recruitment.country.remove_construction_project(recruitment.project);
	if (recruitment.pop != nullptr) {
		recruitment.pop->release_regiment();
	}
}

bool RecruitmentManager::recruit_regiment(
	CountryInstance& country, RegimentType const& regiment_type, ProvinceInstance& province, pop_id_in_province_t pop_id
) {
	if (get_obstacle(country, regiment_type, province) != recruitment_obstacle_t::NONE) {
		return false;
	}

	Pop* recruit = nullptr;
	for (Pop& pop : province.get_mutable_pops()) {
		if (get_free_regiments(pop, regiment_type) == 0 || (!pop_id.is_null() && pop.id_in_province != pop_id)) {
			continue;
		}
		if (recruit == nullptr || pop.get_culture_status() < recruit->get_culture_status()) {
			recruit = &pop;
		}
	}
	if (recruit == nullptr || !recruit->try_recruit()) {
		return false;
	}
	start(regiment_type, country, province, recruit);
	return true;
}

bool RecruitmentManager::build_ship(CountryInstance& country, ShipType const& ship_type, ProvinceInstance& province) {
	if (get_obstacle(country, ship_type, province) != recruitment_obstacle_t::NONE) {
		return false;
	}
	start(ship_type, country, province, nullptr);
	return true;
}

bool RecruitmentManager::cancel(CountryInstance const& country, unique_id_t recruitment_id) {
	for (auto it = recruitments.begin(); it != recruitments.end(); ++it) {
		if (it->unique_id == recruitment_id && &it->country == &country) {
			stop(*it);
			recruitments.erase(it);
			return true;
		}
	}
	return false;
}

void RecruitmentManager::tick(const Date today) {
	for (auto it = recruitments.begin(); it != recruitments.end();) {
		UnitRecruitment& recruitment = *it;
		CountryInstance& country = recruitment.country;
		ProvinceInstance& province = recruitment.province;

		if (province.get_owner() != &country) {
			stop(recruitment);
			it = recruitments.erase(it);
			continue;
		}

		if (recruitment.is_gathering_goods() && recruitment.project.is_everything_gathered()) {
			country.remove_construction_project(recruitment.project);
			recruitment.start_date = today;
			recruitment.end_date = today + get_build_time(country, recruitment.unit_type);
		}

		// In an occupied province the unit has to wait until the province is free
		if (
			!recruitment.is_gathering_goods() && *recruitment.end_date <= today && province.get_controller() == &country
		) {
			// The regiment keeps the place in the pop
			unit_instance_manager.add_new_unit(country, recruitment.unit_type, province, recruitment.pop);
			it = recruitments.erase(it);
			continue;
		}
		++it;
	}
}
