#include "WarWorld.hpp"

#include <snitch/snitch_macros_check.hpp>
#include <snitch/snitch_macros_misc.hpp>
#include <snitch/snitch_macros_test_case.hpp>

using namespace OpenVic;
using OpenVic::testing::WarWorld;

TEST_CASE("Armies march to where they are sent and arrive when expected", "[military][unit-movement]") {
	WarWorld world;
	ArmyInstance& army = world.add_army(1, 1, { "infantry", "cavalry" });

	world.move(army, 3);
	REQUIRE(army.get_path().size() == 2);
	// 200 at the 24 a day of the infantry
	const Date expected = world.instance->get_today() + Timespan(9);
	CHECK(army.get_movement_arrival_date() == expected);

	world.pass_days(4);
	CHECK(WarWorld::get_place(army) == 1);
	world.pass_days(1);
	CHECK(WarWorld::get_place(army) == 2);
	CHECK(army.get_movement_arrival_date() == expected);
	CHECK(world.get_province(1).get_armies().empty());
	CHECK(world.get_province(2).get_armies().size() == 1);
	world.pass_days(3);
	CHECK(WarWorld::get_place(army) == 2);
	world.pass_days(1);
	CHECK(WarWorld::get_place(army) == 3);
	CHECK(world.instance->get_today() == expected);
	CHECK_FALSE(army.is_moving());
	CHECK(army.get_movement_progress() == 0);
}

TEST_CASE("Terrain slows armies down and railroads speed them up", "[military][unit-movement]") {
	WarWorld world;
	ProvinceInstance& hills = world.get_province(5);
	ArmyInstance& army = world.add_army(3, 6, { "infantry" });
	UnitMovement const& movement = world.instance->get_unit_instance_manager().get_movement();
	MapInstance& map = world.instance->get_map_instance();

	CHECK(movement.get_step_cost(map, army, world.get_province(6), hills) == 200);

	ProvinceHistoryManager& histories = world.definitions->get_history_manager().get_province_manager();
	REQUIRE(histories.load_province_history_file(
		*world.definitions, hills.province_definition, world.parse("terrain = hills")
	));
	for (auto const& [date, entry] : histories.get_province_history(&hills.province_definition)->get_entries()) {
		REQUIRE(hills.apply_history_to_province(*entry, world.instance->get_country_instance_manager()));
	}
	CHECK(movement.get_step_cost(map, army, world.get_province(6), hills) == 600);
	const_cast<BuildingInstance&>(hills.get_buildings()[province_building_index_t(1)]).set_level(building_level_t(4));
	CHECK(movement.get_step_cost(map, army, world.get_province(6), hills) == 300);
}

TEST_CASE("Armies need access to enter other countries", "[military][unit-movement]") {
	WarWorld world;
	ArmyInstance& army = world.add_army(1, 3, { "infantry" });

	// Peace, and never over an impassable border or the sea
	for (uint32_t province : { 4, 5, 6, 7 }) {
		world.move(army, province);
		CHECK_FALSE(army.is_moving());
	}

	world.get_country(1).set_military_access_to(world.get_country(2));
	world.move(army, 4);
	CHECK(army.is_moving());

	// 1 and 6 only share an impassable border
	world.get_country(1).set_at_war_with(world.get_country(3));
	ArmyInstance& other = world.add_army(1, 1, { "infantry" });
	world.move(other, 6);
	REQUIRE(other.is_moving());
	CHECK(&other.get_path().front().get() != &world.get_province(6));

	SECTION("losing access on the way stops the army") {
		world.get_country(1).set_military_access_to(world.get_country(2), false);
		world.pass_days(1);
		CHECK_FALSE(army.is_moving());
		CHECK(WarWorld::get_place(army) == 3);
	}
	SECTION("losing access after arriving still lets the army go home") {
		world.pass_days(5);
		REQUIRE(WarWorld::get_place(army) == 4);
		world.get_country(1).set_military_access_to(world.get_country(2), false);
		world.move(army, 2);
		world.pass_days(9);
		CHECK(WarWorld::get_place(army) == 2);
	}
}

TEST_CASE("Orders can be stopped, changed and queued", "[military][unit-movement]") {
	WarWorld world;
	ArmyInstance& army = world.add_army(1, 2, { "infantry" });

	world.move(army, 1);
	world.pass_days(2);
	CHECK(army.get_movement_progress() == 48);
	world.move(army, 1);
	CHECK(army.get_movement_progress() == 48); // Repeating an order doesn't start over
	world.move(army, 3);
	CHECK(army.get_movement_progress() == 0);
	world.move(army, 2);
	CHECK_FALSE(army.is_moving());

	world.move(army, 1);
	world.move(army, 3, true);
	REQUIRE(army.get_path().size() == 3);
	world.pass_days(13);
	CHECK(WarWorld::get_place(army) == 3);
	CHECK_FALSE(army.is_moving());
}

TEST_CASE("A country can't give orders to others", "[military][unit-movement]") {
	WarWorld world;
	ArmyInstance& army = world.add_army(1, 1, { "infantry", "infantry" });
	const country_index_t other { 2 };

	world.order<move_unit_group_argument_t>(other, army.unique_id, world.get_province(2).index, false);
	world.order<split_unit_group_argument_t>(other, army.unique_id);
	world.order<transfer_unit_argument_t>(
		other, army.get_units()[0].get().unique_id, army.get_units()[0].get().unique_id
	);
	CHECK_FALSE(army.is_moving());
	CHECK(army.get_unit_count() == 2);
	CHECK(world.get_country(1).get_army_count() == 1);
}

TEST_CASE("Armies can be split and merged", "[military][unit-movement]") {
	WarWorld world;
	const country_index_t index { 1 };
	CountryInstance& country = world.get_country(1);
	ArmyInstance& army = world.add_army(1, 1, { "infantry", "infantry", "infantry", "cavalry", "infantry", "cavalry" });

	world.order<split_unit_group_argument_t>(index, army.unique_id);
	REQUIRE(country.get_army_count() == 2);
	ArmyInstance& half = country.get_armies().back();
	for (ArmyInstance const* part : { &army, &half }) {
		CHECK(part->get_unit_category_count(UnitType::unit_category_t::INFANTRY) == 2);
		CHECK(part->get_unit_category_count(UnitType::unit_category_t::CAVALRY) == 1);
		CHECK(part->get_total_strength() == 9);
	}
	CHECK(half.get_name() == "1st Army");
	CHECK(world.get_province(1).get_armies().size() == 2);

	// Two chosen regiments become a third army
	const unique_id_t first = army.get_units()[0].get().unique_id, second = army.get_units()[1].get().unique_id;
	world.order<transfer_unit_argument_t>(index, first, first);
	world.order<transfer_unit_argument_t>(index, second, first);
	REQUIRE(country.get_army_count() == 3);
	CHECK(army.get_unit_count() == 1);
	CHECK(country.get_armies().back().get().get_unit_count() == 2);
	CHECK(country.get_armies().back().get().get_name() == "2nd Army");

	// Groups in different places stay apart
	const unique_id_t half_id = half.unique_id, third_id = country.get_armies().back().get().unique_id;
	world.move(half, 2);
	world.pass_days(5);
	world.order<merge_unit_groups_argument_t>(index, army.unique_id, half_id);
	CHECK(country.get_army_count() == 3);

	world.order<merge_unit_groups_argument_t>(index, army.unique_id, third_id);
	CHECK(country.get_army_count() == 2);
	CHECK(army.get_unit_count() == 3);
	CHECK(world.instance->get_unit_instance_manager().get_unit_instance_group_by_unique_id(third_id) == nullptr);

	// The last unit takes its group with it
	world.move(half, 1);
	world.pass_days(5);
	while (world.instance->get_unit_instance_manager().get_unit_instance_group_by_unique_id(half_id) != nullptr) {
		world.order<transfer_unit_argument_t>(
			index, half.get_units()[0].get().unique_id, army.get_units()[0].get().unique_id
		);
	}
	CHECK(country.get_army_count() == 1);
	CHECK(army.get_unit_count() == 6);
	CHECK(world.get_province(1).get_armies().size() == 1);
	world.pass_days(1);
}

TEST_CASE("Navies sail the sea but not over land", "[military][unit-movement]") {
	WarWorld world;
	NavyInstance& navy = world.add_navy(1, 8);

	world.move(navy, 1); // No port
	CHECK_FALSE(navy.is_moving());
	world.move(navy, 7);
	world.pass_days(3);
	CHECK(WarWorld::get_place(navy) == 7);
	CHECK(world.get_province(7).get_navies().size() == 1);
}
