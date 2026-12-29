#include "openvic-simulation/country/CountryInstance.hpp"
#include "openvic-simulation/economy/BuildingType.hpp"
#include "openvic-simulation/economy/ConstructionProject.hpp"
#include "openvic-simulation/InstanceManager.hpp"
#include "openvic-simulation/misc/GameAction.hpp"

#include "World.hpp"
#include <snitch/snitch_macros_check.hpp>
#include <snitch/snitch_macros_test_case.hpp>

using namespace OpenVic;
using OpenVic::testing::World;
using enum BuildingInstance::ExpansionState;

namespace {
	constexpr province_building_index_t FORT { 0 };

	struct PlayerWorld : World {
		CountryInstance& player = get_country(1);
		ProvinceInstance& province = **player.get_owned_provinces().begin();
		BuildingInstance const& fort = province.get_buildings()[FORT];

		PlayerWorld() {
			for (CountryInstance& country : instance->get_country_instance_manager().get_country_instances()) {
				country.set_ai(false);
			}
			instance->force_tick_and_update();
			REQUIRE(fort.get_expansion_state() == CanExpand);
		}

		void order_fort() {
			REQUIRE(instance->queue_game_action<expand_province_building_argument_t>(player.index, province.index, FORT));
		}
	};
}

TEST_CASE("Construction waits for goods, pays for them and then takes the build time", "[economy][construction]") {
	PlayerWorld world;
	world.give_cash(world.player, 100);
	world.order_fort();

	for (size_t day = 0; day < 50; ++day) {
		world.instance->force_tick_and_update();
	}
	CHECK(world.fort.get_expansion_state() == Preparing);
	CHECK(world.fort.get_construction_project().get_gathered_proportion() == 0);
	CHECK(world.player.get_cash_stockpile().load() == 100);
	CHECK(world.player.get_outstanding_construction_cost() > 0);

	const fixed_point_t needed = world.player.get_construction_goods_cost(world.fort.building_type).begin()->second;
	CHECK(needed >= 1);

	size_t gathering_days = 0;
	while (world.fort.get_expansion_state() == Preparing) {
		world.tick_with_iron(1000);
		REQUIRE(++gathering_days < 50);
	}
	CHECK(gathering_days >= ConstructionProject::DAYS_TO_GATHER);
	CHECK(world.fort.get_expansion_state() == Expanding);

	// Roughly the price of the goods, which drops while there is far more iron than anyone wants
	const fixed_point_t spent = 100 - world.player.get_cash_stockpile().load();
	CHECK(spent > needed / 2);
	CHECK(spent < needed * 2);
	CHECK(world.player.get_good_data(world.get_iron()).stockpile_amount < needed / 10);

	size_t building_days = 0;
	while (world.fort.get_level() == building_level_t(0)) {
		world.instance->force_tick_and_update();
		REQUIRE(++building_days <= 100);
	}
	CHECK(building_days == 100);
	CHECK(100 - world.player.get_cash_stockpile().load() == spent);
	CHECK(world.fort.get_expansion_state() == CanExpand);
}

TEST_CASE("Construction without money never puts a country in debt", "[economy][construction]") {
	PlayerWorld world;
	world.order_fort();
	for (size_t day = 0; day < 10; ++day) {
		world.tick_with_iron(1000);
	}
	CHECK(world.fort.get_construction_project().get_gathered_proportion() == 0);

	world.give_cash(world.player, fixed_point_t::_0_25);
	for (size_t day = 0; day < 60; ++day) {
		world.tick_with_iron(1000);
		REQUIRE(world.player.get_cash_stockpile().load() >= 0);
	}
	CHECK(world.fort.get_expansion_state() == Preparing);
	CHECK(world.fort.get_construction_project().get_gathered_proportion() > 0);
}

TEST_CASE("Losing a province cancels its construction", "[economy][construction]") {
	PlayerWorld world;
	world.give_cash(world.player, 100);
	world.order_fort();
	world.tick_with_iron(1000);
	REQUIRE(world.fort.get_expansion_state() == Preparing);

	CountryInstance& conqueror = world.get_country(2);
	REQUIRE(world.province.set_owner(&conqueror));
	REQUIRE(world.province.set_controller(&conqueror));
	world.tick_with_iron(1000);
	world.tick_with_iron(1000);
	CHECK(world.fort.get_expansion_state() == CanExpand);
	CHECK(world.player.get_construction_projects().empty());

	// The new owner pays for its own construction
	world.give_cash(conqueror, 100);
	REQUIRE(world.instance->queue_game_action<expand_province_building_argument_t>(conqueror.index, world.province.index, FORT));
	const fixed_point_t player_cash = world.player.get_cash_stockpile().load();
	for (size_t day = 0; day < 10; ++day) {
		world.tick_with_iron(1000);
	}
	CHECK(world.player.get_cash_stockpile().load() == player_cash);
	CHECK(conqueror.get_cash_stockpile().load() < 100);
}

TEST_CASE("Only naval bases cost money on top of the goods", "[economy][construction]") {
	BuildingType::building_type_args_t args {};
	args.type = "naval_base";
	args.cost = 15000;
	args.port = true;
	const BuildingType naval_base { building_type_index_t(0), std::nullopt, "naval_base", args };
	CHECK(naval_base.get_money_cost(building_level_t(1)) == 0);
	CHECK(naval_base.get_money_cost(building_level_t(2)) == 15000);
	CHECK(naval_base.get_money_cost(building_level_t(3)) == 30000);
	CHECK(naval_base.get_money_cost(building_level_t(6)) == 240000);

	args.port = false;
	const BuildingType fort { building_type_index_t(1), std::nullopt, "fort", args };
	CHECK(fort.get_money_cost(building_level_t(5)) == 0);
}
