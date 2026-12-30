#include "WarWorld.hpp"

#include <snitch/snitch.hpp>

using namespace OpenVic;
using namespace OpenVic::testing;

static constexpr country_index_t COUNTRY { 1 };

TEST_CASE("Leaders are created and assigned by order", "[military][leaders]") {
	WarWorld world;
	CountryInstance& country = world.get_country(1);
	country.set_auto_create_leaders(false);
	country.set_auto_assign_leaders(false);
	ArmyInstance& army = world.add_army(1, 1, { "infantry" });
	ArmyInstance& other_army = world.add_army(1, 2, { "infantry" });
	NavyInstance& navy = world.add_navy(1, 7);
	ArmyInstance& foreign_army = world.add_army(2, 4, { "infantry" });

	country.set_leadership_point_stockpile(25);
	world.pass_days(1);
	CHECK(country.get_create_leader_count() == 2);
	CHECK(country.get_leader_count() == 0);

	world.order<create_leader_argument_t>(COUNTRY, unit_branch_t::LAND);
	world.order<create_leader_argument_t>(COUNTRY, unit_branch_t::NAVAL);
	REQUIRE(country.get_general_count() == 1);
	REQUIRE(country.get_admiral_count() == 1);
	CHECK(country.get_leadership_point_stockpile() == 5);
	world.pass_days(1);
	CHECK(army.get_leader() == nullptr);

	LeaderInstance const& general = country.get_generals()[0];
	world.order<assign_leader_argument_t>(COUNTRY, general.unique_id, army.unique_id);
	CHECK(army.get_leader() == &general);
	CHECK(general.get_unit_instance_group() == &army);

	// Leaders can only lead one group, of their own country and branch
	world.order<assign_leader_argument_t>(COUNTRY, general.unique_id, other_army.unique_id);
	CHECK(army.get_leader() == nullptr);
	CHECK(other_army.get_leader() == &general);
	world.order<assign_leader_argument_t>(COUNTRY, general.unique_id, navy.unique_id);
	world.order<assign_leader_argument_t>(COUNTRY, general.unique_id, foreign_army.unique_id);
	world.order<assign_leader_argument_t>(country_index_t { 2 }, general.unique_id, foreign_army.unique_id);
	CHECK(navy.get_leader() == nullptr);
	CHECK(foreign_army.get_leader() == nullptr);
	CHECK(other_army.get_leader() == &general);

	world.order<assign_leader_argument_t>(COUNTRY, general.unique_id, unique_id_t { 0 });
	CHECK(other_army.get_leader() == nullptr);
	CHECK(general.get_unit_instance_group() == nullptr);
}

TEST_CASE("Leaders are created and assigned by themselves", "[military][leaders]") {
	WarWorld world;
	CountryInstance& country = world.get_country(1);
	ArmyInstance& small_army = world.add_army(1, 1, { "infantry" });
	ArmyInstance& big_army = world.add_army(1, 2, { "infantry", "infantry" });
	NavyInstance& navy = world.add_navy(1, 7);

	// Enough for one, so the bigger army gets it
	country.set_leadership_point_stockpile(10);
	world.pass_days(3);
	CHECK(country.get_leader_count() == 1);
	CHECK(big_army.get_leader() != nullptr);
	CHECK(small_army.get_leader() == nullptr);

	// Not more than there are armies and navies
	country.set_leadership_point_stockpile(30);
	world.pass_days(5);
	CHECK(country.get_general_count() == 2);
	CHECK(country.get_admiral_count() == 1);
	CHECK(small_army.get_leader() != nullptr);
	CHECK(navy.get_leader() != nullptr);
	CHECK(country.get_leadership_point_stockpile() == 10);

	// Leaders the player doesn't want to use stay without an army
	LeaderInstance const& general = *small_army.get_leader();
	world.order<set_use_leader_argument_t>(general.unique_id, false);
	world.order<assign_leader_argument_t>(COUNTRY, general.unique_id, unique_id_t { 0 });
	world.pass_days(3);
	CHECK(small_army.get_leader() == nullptr);
	world.order<set_use_leader_argument_t>(general.unique_id, true);
	world.pass_days(1);
	CHECK(small_army.get_leader() == &general);
}
