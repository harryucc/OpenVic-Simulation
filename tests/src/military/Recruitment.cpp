#include "openvic-simulation/dataloader/Dataloader.hpp"
#include "openvic-simulation/economy/trading/MarketInstance.hpp"
#include "openvic-simulation/economy/trading/MarketSellOrder.hpp"
#include "openvic-simulation/military/UnitRecruitment.hpp"
#include "openvic-simulation/misc/GameAction.hpp"

#include "WarWorld.hpp"
#include <snitch/snitch_macros_check.hpp>
#include <snitch/snitch_macros_test_case.hpp>

using namespace OpenVic;
using OpenVic::testing::WarWorld;
using enum recruitment_obstacle_t;

namespace {
	constexpr pop_id_in_province_t ANY_POP { 0 };

	// Ports are read from the map image, which the test map doesn't have
	template<bool ProvinceDefinition::*Port, ProvinceDefinition const* ProvinceDefinition::*Sea>
	struct PortSetter {
		friend void set_port(ProvinceDefinition& province, ProvinceDefinition const& sea) {
			province.*Port = true;
			province.*Sea = &sea;
		}
	};
	void set_port(ProvinceDefinition& province, ProvinceDefinition const& sea);
	template struct PortSetter<&ProvinceDefinition::port, &ProvinceDefinition::port_adjacent_province>;

	struct RecruitmentWorld : WarWorld {
		CountryInstance& country = get_country(1);
		RecruitmentManager& manager = instance->get_recruitment_manager();
		RegimentType const& infantry = get_regiment_type("infantry");
		RegimentType const& guard = get_regiment_type("guard");
		ShipType const& frigate =
			*definitions->get_military_manager().get_unit_type_manager().get_ship_type_by_identifier("frigate");
		ShipType const& ironclad =
			*definitions->get_military_manager().get_unit_type_manager().get_ship_type_by_identifier("ironclad");

		RecruitmentWorld() {
			CountryHistoryManager& histories = definitions->get_history_manager().get_country_manager();
			Dataloader dataloader;
			REQUIRE(histories.load_country_history_file(
				*definitions, dataloader, country.country_definition,
				definitions->get_politics_manager().get_ideology_manager().get_ideologies(),
				definitions->get_politics_manager().get_government_type_manager().get_government_types(),
				parse("civilized = yes primary_culture = native")
			));
			for (auto const& [date, entry] : histories.get_country_history(country.country_definition)->get_entries()) {
				REQUIRE(country.apply_history_to_country(
					*entry, instance->get_country_instance_manager(), instance->get_global_flags(), instance->get_map_instance()
				));
			}
			for (UnitType const* type : std::initializer_list<UnitType const*> { &infantry, &guard, &frigate, &ironclad }) {
				REQUIRE(country.unlock_unit_type(*type));
			}
			country.report_pop_income_tax(definitions->get_pop_manager().get_pop_types().front(), 1000, 1000);
			set_port(get_province_definition("1"), get_province_definition("7"));
			pass_days(1);
		}

		void recruit(RegimentType const& type, uint32_t province) {
			order<start_land_unit_recruitment_argument_t>(country.index, type.index, get_province(province).index, ANY_POP);
		}
		void build(ShipType const& type, uint32_t province) {
			order<start_ship_construction_argument_t>(country.index, type.index, get_province(province).index);
		}
		void set_naval_base(uint32_t province, int32_t level) {
			for (BuildingInstance const& building : get_province(province).get_buildings()) {
				if (building.building_type.naval_capacity > 0) {
					const_cast<BuildingInstance&>(building).set_level(building_level_t(level));
				}
			}
		}
		// Days with iron for sale, as nobody produces any
		void pass_days_with_iron(uint32_t days) {
			memory::vector<fixed_point_t> reusable_vector;
			for (uint32_t day = 0; day < days; ++day) {
				instance->get_market_instance().place_market_sell_order(
					{
						definitions->get_economy_manager().get_good_definition_manager().get_good_definitions().front().index,
						std::nullopt, 1000, nullptr, [](void*, SellResult const&, memory::vector<fixed_point_t>&) -> void {}
					},
					reusable_vector
				);
				instance->force_tick_and_update();
			}
		}
		UnitRecruitment const& get_recruitment() const {
			REQUIRE(manager.get_recruitments().size() == 1);
			return *manager.get_recruitments().begin();
		}
	};
}

TEST_CASE("A regiment needs goods and then the build time", "[military][recruitment]") {
	RecruitmentWorld world;
	world.add_soldiers(1, "native", 2000);
	world.pass_days(1);
	CHECK(world.manager.get_available_regiments(world.country, world.infantry, world.get_province(1)) == 1);

	world.recruit(world.infantry, 1);
	CHECK(world.manager.get_available_regiments(world.country, world.infantry, world.get_province(1)) == 0);
	CHECK(world.manager.get_obstacle(world.country, world.infantry, world.get_province(1)) == NO_SOLDIERS);

	// There is no iron
	world.pass_days(60);
	CHECK(world.get_recruitment().is_gathering_goods());
	CHECK(world.get_recruitment().get_progress(world.instance->get_today()) == 0);
	CHECK(world.country.get_armies().empty());

	uint32_t gathering_days = 0;
	while (world.get_recruitment().is_gathering_goods()) {
		world.pass_days_with_iron(1);
		REQUIRE(++gathering_days < 60);
	}
	CHECK(gathering_days >= 30);
	CHECK(world.country.get_construction_projects().empty());

	world.pass_days(15);
	CHECK(world.get_recruitment().get_progress(world.instance->get_today()) == fixed_point_t::_0_50);
	world.pass_days(14);
	CHECK(world.country.get_armies().empty());
	world.pass_days(1);
	CHECK(world.manager.get_recruitments().empty());
	REQUIRE(world.country.get_armies().size() == 1);

	ArmyInstance const& army = world.country.get_armies().front();
	CHECK(WarWorld::get_place(army) == 1);
	REQUIRE(army.get_unit_count() == 1);
	CHECK(army.get_units().front().get().unit_type == world.infantry);
	CHECK(army.get_regiment_instances().front().get().get_pop() == &*world.get_province(1).get_pops().begin());
	// It can be used like any other army
	world.move(army, 2);
	CHECK(army.is_moving());
	CHECK(world.manager.get_available_regiments(world.country, world.infantry, world.get_province(1)) == 0);
}

TEST_CASE("Regiments only take soldiers with the right culture and prefer those with fewer rights", "[military][recruitment]") {
	RecruitmentWorld world;
	world.add_soldiers(1, "foreign", 2000);
	world.pass_days(1);
	CHECK(world.manager.get_available_regiments(world.country, world.infantry, world.get_province(1)) == 1);
	CHECK(world.manager.get_obstacle(world.country, world.guard, world.get_province(1)) == NO_SOLDIERS);
	world.recruit(world.guard, 1);
	CHECK(world.manager.get_recruitments().empty());

	world.add_soldiers(1, "native", 2000);
	world.add_soldiers(2, "native", 500); // too few people
	world.pass_days(1);
	CHECK(world.manager.get_available_regiments(world.country, world.infantry, world.get_province(1)) == 2);
	CHECK(world.manager.get_available_regiments(world.country, world.infantry, world.get_province(2)) == 0);
	world.recruit(world.infantry, 1);
	CHECK(world.get_recruitment().pop->culture.get_identifier() == "foreign");
	CHECK(world.manager.get_obstacle(world.country, world.guard, world.get_province(1)) == NONE);
}

TEST_CASE("Recruiting needs an unlocked type and an own province without enemies", "[military][recruitment]") {
	RecruitmentWorld world;
	for (uint32_t province : { 1, 2, 4 }) {
		world.add_soldiers(province, "native", 2000);
	}
	world.pass_days(1);
	CHECK(world.manager.get_obstacle(world.country, world.get_regiment_type("cavalry"), world.get_province(1)) == NOT_UNLOCKED);
	CHECK(world.manager.get_obstacle(world.country, world.infantry, world.get_province(4)) == NOT_OWNED);
	REQUIRE(world.get_province(2).set_controller(&world.get_country(2)));
	CHECK(world.manager.get_obstacle(world.country, world.infantry, world.get_province(2)) == OCCUPIED);
	world.recruit(world.infantry, 2);
	CHECK(world.manager.get_recruitments().empty());

	// Recruits wait while their province is occupied and are lost with it
	world.recruit(world.infantry, 1);
	REQUIRE(world.get_province(1).set_controller(&world.get_country(2)));
	world.pass_days_with_iron(100);
	CHECK(world.get_recruitment().get_progress(world.instance->get_today()) == 1);
	CHECK(world.country.get_armies().empty());
	REQUIRE(world.get_province(1).set_owner(&world.get_country(2)));
	world.pass_days(1);
	CHECK(world.manager.get_recruitments().empty());
	CHECK(world.country.get_armies().empty());
	CHECK(world.get_province(1).get_pops().begin()->get_regiment_count() == 0);
}

TEST_CASE("Recruitment can be cancelled by its own country", "[military][recruitment]") {
	RecruitmentWorld world;
	world.add_soldiers(1, "native", 2000);
	world.pass_days(1);
	world.recruit(world.infantry, 1);
	world.pass_days_with_iron(5);
	const unique_id_t id = world.get_recruitment().unique_id;

	world.order<cancel_unit_recruitment_argument_t>(world.get_country(2).index, id);
	CHECK(world.manager.get_recruitments().size() == 1);
	world.order<cancel_unit_recruitment_argument_t>(world.country.index, id);
	CHECK(world.manager.get_recruitments().empty());
	CHECK(world.country.get_construction_projects().empty());
	CHECK(world.manager.get_available_regiments(world.country, world.infantry, world.get_province(1)) == 1);
	world.pass_days_with_iron(5);
}

TEST_CASE("Ships need a big enough naval base", "[military][recruitment]") {
	RecruitmentWorld world;
	CHECK(world.manager.get_obstacle(world.country, world.frigate, world.get_province(1)) == NO_PORT);
	world.set_naval_base(1, 1);
	world.set_naval_base(2, 1); // has no coast
	CHECK(world.manager.get_obstacle(world.country, world.frigate, world.get_province(1)) == NONE);
	CHECK(world.manager.get_obstacle(world.country, world.frigate, world.get_province(2)) == NO_PORT);
	CHECK(world.manager.get_obstacle(world.country, world.ironclad, world.get_province(1)) == PORT_TOO_SMALL);
	world.set_naval_base(1, 2);
	CHECK(world.manager.get_obstacle(world.country, world.ironclad, world.get_province(1)) == NONE);

	world.build(world.ironclad, 1);
	CHECK(world.manager.get_obstacle(world.country, world.ironclad, world.get_province(1)) == PORT_BUSY);
	world.build(world.ironclad, 1);
	world.build(world.frigate, 1);
	CHECK(world.manager.get_recruitments().size() == 2);

	world.pass_days_with_iron(100);
	CHECK(world.manager.get_recruitments().empty());
	REQUIRE(world.country.get_navies().size() == 2);
	NavyInstance const& navy = world.country.get_navies().front();
	CHECK(WarWorld::get_place(navy) == 1);
	CHECK(navy.get_unit_count() == 1);
	world.move(navy, 8);
	CHECK(navy.is_moving());
}
