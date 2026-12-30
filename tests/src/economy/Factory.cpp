#include <cstdlib>

#include "openvic-simulation/country/CountryInstance.hpp"
#include "openvic-simulation/economy/BuildingType.hpp"
#include "openvic-simulation/economy/production/FactoryProducer.hpp"
#include "openvic-simulation/economy/production/ProductionType.hpp"
#include "openvic-simulation/economy/trading/BuyUpToOrder.hpp"
#include "openvic-simulation/InstanceManager.hpp"
#include "openvic-simulation/map/State.hpp"
#include "openvic-simulation/misc/GameAction.hpp"
#include "openvic-simulation/population/FactoryRecruitment.hpp"
#include "openvic-simulation/population/PopType.hpp"

#include "World.hpp"
#include <snitch/snitch_macros_check.hpp>
#include <snitch/snitch_macros_test_case.hpp>

using namespace OpenVic;
using OpenVic::testing::World;

namespace {
	constexpr std::string_view PLANNED = "civilized = yes ruling_party = planned_economy";
	constexpr std::string_view LAISSEZ_FAIRE = "civilized = yes ruling_party = laissez_faire";
	constexpr std::string_view TWO_LEVELS = "state_building = { level = 2 building = steel_mill upgrade = yes }";
	constexpr std::string_view WORKERS =
		"craftsmen = { culture = culture religion = faith size = 3000 } "
		"clerks = { culture = culture religion = faith size = 1000 } "
		"capitalists = { culture = culture religion = faith size = 100 }";

	// A country with workers, in a world which sells iron and buys steel
	struct FactoryWorld : World {
		CountryInstance& player = get_country(1);
		ProvinceInstance& province = **player.get_owned_provinces().begin();
		State& state = *province.get_state();
		BuildingType const& steel_mill =
			*definitions->get_economy_manager().get_building_type_manager().get_building_type_by_identifier("steel_mill");
		GoodDefinition const& steel = steel_mill.production_type->output_good;
		fixed_point_t money_from_iron, money_for_steel, steel_bought;

		FactoryWorld(std::string_view province_history = "", std::string_view pops = WORKERS, std::string_view country = PLANNED)
			: World { history_t { country, province_history, pops } } {
			for (CountryInstance& other : instance->get_country_instance_manager().get_country_instances()) {
				other.set_ai(false);
			}
			instance->force_tick_and_update();
		}

		FactoryProducer& get_mill() {
			FactoryProducer* const mill = state.get_factory(steel_mill);
			REQUIRE(mill != nullptr);
			return *mill;
		}

		void trade_and_tick(const fixed_point_t iron_quantity, const fixed_point_t steel_quantity) {
			MarketInstance& market = instance->get_market_instance();
			memory::vector<fixed_point_t> reusable_vector;
			if (iron_quantity > 0) {
				market.place_market_sell_order(
					{
						get_iron().index, std::nullopt, iron_quantity, this,
						[](void* world, SellResult const& result, memory::vector<fixed_point_t>&) -> void {
							static_cast<FactoryWorld*>(world)->money_from_iron += result.money_gained;
						}
					},
					reusable_vector
				);
			}
			if (steel_quantity > 0) {
				market.place_buy_up_to_order({
					steel.index, std::nullopt, steel_quantity, steel_quantity * 100, this,
					[](void* const world, BuyResult const& result) -> void {
						static_cast<FactoryWorld*>(world)->money_for_steel += result.money_spent_total;
						static_cast<FactoryWorld*>(world)->steel_bought += result.quantity_bought;
					}
				});
			}
			instance->force_tick_and_update();
		}

		fixed_point_t get_pop_cash() {
			fixed_point_t cash = 0;
			for (Pop const& pop : province.get_mutable_pops()) {
				cash += pop.get_cash().get_copy_of_value();
			}
			return cash;
		}
	};
}

TEST_CASE("Starting factories hire workers, buy, produce, sell and pay", "[economy][factory]") {
	FactoryWorld world { TWO_LEVELS };
	FactoryProducer& mill = world.get_mill();
	CHECK(mill.building.get_level() == building_level_t(2));
	CHECK(mill.get_max_employee_count() == 2000);

	const fixed_point_t money_at_start = mill.get_budget() + world.get_pop_cash() + world.player.get_cash_stockpile().load();
	for (size_t day = 0; day < 60; ++day) {
		world.trade_and_tick(1000, 1000);
	}

	// A fifth are clerks, craftsmen do the rest
	CHECK(mill.get_total_employee_count() == 2000);
	CHECK(std::abs(mill.get_employees_per_job()[0] - 1600) <= 1);
	CHECK(std::abs(mill.get_employees_per_job()[1] - 400) <= 1);
	int64_t employed = 0;
	for (Pop const& pop : world.province.get_mutable_pops()) {
		if (pop.get_type().get_identifier() != "capitalists") {
			employed += type_safe::get(pop.get_size() - pop.get_unemployed());
		} else {
			CHECK(pop.get_factory_owner_income() > 0);
		}
	}
	CHECK(employed == 2000);

	// 2 levels x 5 steel x 80% throughput x (1 + 1.5 x 20% clerks)
	CHECK(mill.get_input_satisfaction() == 1);
	CHECK(mill.get_output_quantity_yesterday() > fixed_point_t(1039) / 100);
	CHECK(mill.get_output_quantity_yesterday() < fixed_point_t(1041) / 100);
	CHECK(mill.get_average_profit() > 0);
	CHECK(world.steel_bought > 0);
	CHECK(world.state.get_industrial_power() > 0);
	CHECK(world.player.get_industrial_power_untracked() > 0);

	// Money only moves. What was earned in the last tick is counted in the next one, and rounding loses a tiny bit.
	fixed_point_t money_now = mill.get_budget() + mill.get_revenue_yesterday()
		+ world.get_pop_cash() + world.player.get_cash_stockpile().load();
	for (FactoryProducer::input_t const& input : mill.get_inputs()) {
		money_now -= input.spent;
	}
	CHECK((money_now - (money_at_start + world.money_for_steel - world.money_from_iron)).abs() < fixed_point_t(1) / 10);
	// The money doesn't pile up in the factory
	CHECK(mill.get_budget() < 400);
}

TEST_CASE("Factories stop using money when they make a loss, and recover", "[economy][factory]") {
	FactoryWorld world { TWO_LEVELS };
	FactoryProducer& mill = world.get_mill();

	for (size_t day = 0; day < 100; ++day) {
		world.trade_and_tick(1000, 0); // nobody buys steel
	}
	CHECK(mill.get_activity() < fixed_point_t(1) / 4);
	CHECK(mill.get_budget() > 0);

	for (size_t day = 0; day < 200; ++day) {
		world.trade_and_tick(1000, 1000);
	}
	CHECK(mill.get_activity() == 1);
	CHECK(mill.get_average_profit() > 0);
}

TEST_CASE("Factories wait for inputs and share scarce workers", "[economy][factory]") {
	FactoryWorld world { TWO_LEVELS, "craftsmen = { culture = culture religion = faith size = 500 }" };
	FactoryProducer& mill = world.get_mill();
	for (size_t day = 0; day < 50; ++day) {
		world.trade_and_tick(0, 1000);
	}
	CHECK(mill.get_output_quantity_yesterday() == 0);
	CHECK(mill.get_budget() > 0);
	CHECK(mill.get_activity() == fixed_point_t(1) / 10);

	for (size_t day = 0; day < 60; ++day) {
		world.trade_and_tick(1000, 1000);
	}
	CHECK(mill.get_total_employee_count() == 500);
	CHECK(mill.get_output_quantity_yesterday() > 0);
}

TEST_CASE("The player can build, expand, manage and destroy factories", "[economy][factory]") {
	FactoryWorld world;
	GameActionManager const actions { *world.instance };
	const country_index_t country = world.player.index;
	const province_index_t province = world.province.index;
	const building_type_index_t type = world.steel_mill.index;

	CHECK(world.state.can_build_factory(world.steel_mill, world.player));
	CHECK_FALSE(actions.execute_game_action(build_factory_argument_t { country, province, type })); // no money
	CHECK(world.state.get_factories().empty());

	world.give_cash(world.player, 10000);
	const fixed_point_t starting_budget = FactoryProducer::calculate_starting_budget(
		*world.steel_mill.production_type, world.instance->get_market_instance()
	);
	CHECK(starting_budget > 0);
	REQUIRE(actions.execute_game_action(build_factory_argument_t { country, province, type }));
	CHECK(world.player.get_cash_stockpile().load() == 10000 - starting_budget);
	CHECK_FALSE(actions.execute_game_action(build_factory_argument_t { country, province, type })); // only one of a type

	size_t days = 0;
	while (!world.get_mill().is_built()) {
		CHECK(world.get_mill().get_total_employee_count() == 0);
		world.trade_and_tick(1000, 1000);
		REQUIRE(++days < 200);
	}
	CHECK(days >= 130);

	for (size_t day = 0; day < 20; ++day) {
		world.trade_and_tick(1000, 1000);
	}
	CHECK(world.get_mill().get_total_employee_count() == 1000);
	const fixed_point_t industrial_power = world.player.get_industrial_power_untracked();
	CHECK(industrial_power == State::MAX_INDUSTRIAL_POWER_PER_LEVEL);

	REQUIRE(actions.execute_game_action(expand_factory_argument_t { country, province, type }));
	CHECK_FALSE(actions.execute_game_action(expand_factory_argument_t { country, province, type }));
	for (size_t day = 0; day < 150; ++day) {
		world.trade_and_tick(1000, 1000);
	}
	CHECK(world.get_mill().building.get_level() == building_level_t(2));
	CHECK(world.player.get_industrial_power_untracked() == industrial_power * 2);

	REQUIRE(actions.execute_game_action(set_factory_priority_argument_t { country, province, type, 9 }));
	CHECK(world.get_mill().get_hiring_priority() == FactoryProducer::MAX_HIRING_PRIORITY);
	REQUIRE(actions.execute_game_action(set_factory_closed_argument_t { country, province, type, true }));
	world.trade_and_tick(1000, 1000);
	CHECK(world.get_mill().get_total_employee_count() == 0);
	REQUIRE(actions.execute_game_action(set_factory_closed_argument_t { country, province, type, false }));
	world.trade_and_tick(1000, 1000);
	CHECK(world.get_mill().get_total_employee_count() == 2000);

	// While it's being expanded and the goods are still being gathered
	REQUIRE(actions.execute_game_action(expand_factory_argument_t { country, province, type }));
	world.trade_and_tick(1000, 1000);
	REQUIRE(actions.execute_game_action(destroy_factory_argument_t { country, province, type }));
	CHECK(world.state.get_factories().empty());
	world.trade_and_tick(1000, 1000);
	CHECK(world.player.get_construction_projects().empty());
}

TEST_CASE("Subsidies keep a factory without customers running", "[economy][factory]") {
	FactoryWorld world { TWO_LEVELS };
	world.give_cash(world.player, 10000);
	GameActionManager const actions { *world.instance };
	REQUIRE(actions.execute_game_action(set_factory_subsidised_argument_t {
		world.player.index, world.province.index, world.steel_mill.index, true
	}));
	for (size_t day = 0; day < 100; ++day) {
		world.trade_and_tick(1000, 0);
	}
	CHECK(world.get_mill().get_total_employee_count() == 2000);
	CHECK(world.player.get_factory_subsidies_spending_yesterday() > 0);
	CHECK(world.player.get_cash_stockpile().load() < 10000);
}

TEST_CASE("Party rules and conquest apply to factories", "[economy][factory]") {
	FactoryWorld world { TWO_LEVELS, WORKERS, LAISSEZ_FAIRE };
	world.give_cash(world.player, 10000);
	CHECK_FALSE(world.state.can_expand_factory(world.steel_mill, world.player));
	CHECK_FALSE(world.state.can_build_factory(world.steel_mill, world.player));
	CHECK_FALSE(world.state.set_factory_closed(world.steel_mill, world.player, true));
	CHECK_FALSE(world.state.can_expand_factory(world.steel_mill, world.get_country(2)));

	FactoryWorld conquered;
	conquered.give_cash(conquered.player, 10000);
	REQUIRE(conquered.state.build_factory(
		conquered.steel_mill, conquered.player, conquered.instance->get_market_instance(), conquered.instance->get_today()
	));
	conquered.trade_and_tick(1000, 1000);
	REQUIRE(conquered.province.set_owner(&conquered.get_country(2)));
	conquered.trade_and_tick(1000, 1000);
	conquered.trade_and_tick(1000, 1000);
	CHECK(conquered.state.get_factories().empty());
	CHECK(conquered.get_country(2).get_cash_stockpile().load() > 0);
}

TEST_CASE("AI countries build and expand factories they can staff and afford", "[economy][factory][ai-manager]") {
	FactoryWorld world;
	world.give_cash(world.player, 100000);
	world.player.set_ai(true);
	GameActionManager const actions { *world.instance };
	for (size_t day = 0; day < 900; ++day) {
		if (day % 300 == 0) {
			actions.execute_game_action(set_ai_goal_argument_t { world.player.index, ai_goal_t::INDUSTRY });
		}
		world.trade_and_tick(1000, 1000);
	}
	FactoryProducer const& mill = world.get_mill();
	CHECK(mill.building.get_level() >= building_level_t(2));
	CHECK(mill.building.get_level() <= building_level_t(4)); // there are only 4000 workers
	CHECK(world.player.get_cash_stockpile().load() > 0);
}

namespace {
	constexpr std::string_view FARMERS = "farmers = { culture = culture religion = faith size = 100000 }";
	constexpr std::string_view TWO_LEVELS_AND_MINE =
		"trade_goods = iron state_building = { level = 2 building = steel_mill upgrade = yes }";

	int64_t count_people(FactoryWorld& world, std::string_view type) {
		int64_t count = 0;
		for (Pop const& pop : world.province.get_mutable_pops()) {
			if (type.empty() || pop.get_type().get_identifier() == type) {
				count += type_safe::get(pop.get_size());
			}
		}
		return count;
	}
}

TEST_CASE("Farmers become factory workers when there are free jobs", "[economy][factory][recruitment]") {
	FactoryWorld world { TWO_LEVELS_AND_MINE, FARMERS };
	REQUIRE(world.state.get_factories().size() == 1);
	CHECK(world.player.get_industrial_power_untracked() == 2 * fixed_point_t::_0_20); // nobody works there
	CHECK(count_potential_factory_workers(world.state, *world.steel_mill.production_type) > 0);

	const auto count_workers = [&world]() -> int64_t {
		return count_people(world, "craftsmen") + count_people(world, "clerks");
	};
	world.trade_and_tick(1000, 1000);
	for (size_t day = 0; day < 400; ++day) {
		world.trade_and_tick(1000, 1000);
		CHECK(count_people(world, "") == 100000);
		CHECK(count_workers() <= 2000);
	}
	// As many as the factory needs, except for the few who became capitalists since the last recruitment
	CHECK(count_workers() > 1950);
	CHECK(count_people(world, "clerks") > 0);
	CHECK(world.get_mill().get_total_employee_count() > 1950);
	CHECK(count_people(world, "farmers") > 97000);
	CHECK(world.player.get_industrial_power_untracked() > 2 * State::MAX_INDUSTRIAL_POWER_PER_LEVEL * fixed_point_t(95) / 100);
}

TEST_CASE("Nobody leaves the farms for factories which are closed or have enough workers", "[economy][factory][recruitment]") {
	const memory::string pops = memory::fmt::format("{} {}", FARMERS, WORKERS);
	FactoryWorld world { TWO_LEVELS_AND_MINE, pops };
	for (size_t day = 0; day < 100; ++day) {
		world.trade_and_tick(1000, 1000);
	}
	CHECK(count_people(world, "farmers") == 100000);

	FactoryWorld closed_world { TWO_LEVELS_AND_MINE, FARMERS };
	closed_world.get_mill().set_closed(true);
	for (size_t day = 0; day < 100; ++day) {
		closed_world.trade_and_tick(1000, 1000);
	}
	CHECK(count_people(closed_world, "farmers") == 100000);
}
