#include <algorithm>
#include <optional>

#include "openvic-simulation/core/memory/String.hpp"
#include "openvic-simulation/country/CountryInstance.hpp"
#include "openvic-simulation/economy/BuildingType.hpp"
#include "openvic-simulation/economy/PrivateInvestment.hpp"
#include "openvic-simulation/InstanceManager.hpp"
#include "openvic-simulation/map/State.hpp"
#include "openvic-simulation/population/Pop.hpp"
#include "openvic-simulation/population/PopType.hpp"
#include "openvic-simulation/population/SocialMobility.hpp"

#include "World.hpp"
#include <snitch/snitch_macros_check.hpp>
#include <snitch/snitch_macros_misc.hpp>
#include <snitch/snitch_macros_test_case.hpp>

using namespace OpenVic;
using OpenVic::testing::World;

namespace {
	constexpr std::string_view PLANNED = "civilized = yes ruling_party = planned_economy";
	constexpr std::string_view LAISSEZ_FAIRE = "civilized = yes ruling_party = laissez_faire";
	constexpr std::string_view NOBLES_AND_FARMERS =
		"farmers = { culture = culture religion = faith size = 100000 } "
		"aristocrats = { culture = culture religion = faith size = 1000 }";
	constexpr std::string_view CAPITALISTS_AND_WORKERS =
		"craftsmen = { culture = culture religion = faith size = 3000 } "
		"clerks = { culture = culture religion = faith size = 1000 } "
		"capitalists = { culture = culture religion = faith size = 1000 }";

	struct CapitalistWorld : World {
		CountryInstance& country = get_country(1);
		ProvinceInstance& province = **country.get_owned_provinces().begin();
		State& state = *province.get_state();

		CapitalistWorld(std::string_view pops, std::string_view history = LAISSEZ_FAIRE)
			: World { history_t { history, "", pops } } {
			for (CountryInstance& other : instance->get_country_instance_manager().get_country_instances()) {
				other.set_ai(false);
			}
			instance->force_tick_and_update();
		}

		Pop* find_pop(std::string_view type) {
			for (Pop& pop : province.get_mutable_pops()) {
				if (pop.get_type().get_identifier() == type) {
					return &pop;
				}
			}
			return nullptr;
		}

		int32_t get_size(std::string_view type) {
			Pop const* const pop = find_pop(type);
			return pop == nullptr ? 0 : type_safe::get(pop->get_size());
		}

		int64_t get_population() {
			int64_t population = 0;
			for (Pop const& pop : province.get_mutable_pops()) {
				population += type_safe::get(pop.get_size());
			}
			return population;
		}

		fixed_point_t get_pop_cash() {
			fixed_point_t cash = 0;
			for (Pop const& pop : province.get_mutable_pops()) {
				cash += pop.get_cash().get_copy_of_value() + pop.get_savings();
			}
			return cash;
		}

		void run_months(const size_t months, const fixed_point_t iron = 0) {
			for (size_t day = 0; day < months * 30; ++day) {
				if (iron > 0) {
					tick_with_iron(iron);
				} else {
					instance->force_tick_and_update();
				}
			}
		}

		bool is_capitalist_project_started() {
			return std::any_of(
				province.get_buildings().begin(), province.get_buildings().end(), [](BuildingInstance const& building) -> bool {
					return building.get_sponsor() == project_sponsor_t::CAPITALISTS;
				}
			) || !state.get_factories().empty();
		}
	};
}

TEST_CASE("Rich aristocrats become capitalists and take their money along", "[population][capitalists]") {
	CapitalistWorld world { NOBLES_AND_FARMERS, PLANNED };
	CHECK(world.get_size("capitalists") == 0);
	world.find_pop("aristocrats")->add_import_subsidies(100000);
	const fixed_point_t cash = world.get_pop_cash();

	world.run_months(1);
	const int32_t after_one_month = world.get_size("capitalists");
	CHECK(after_one_month > 0);
	CHECK(world.find_pop("capitalists")->get_num_promoted() == after_one_month);
	CHECK(world.find_pop("aristocrats")->get_num_promoted() == -after_one_month);

	world.run_months(11);
	const int32_t capitalists = world.get_size("capitalists");
	CHECK(capitalists > after_one_month * 5);
	CHECK(world.get_size("aristocrats") == 1000 - capitalists);
	CHECK(world.get_size("farmers") == 100000); // they have no money
	CHECK(world.get_population() == 101000);
	CHECK(world.state.get_population_by_type()[world.find_pop("capitalists")->get_type().index] == pop_sum_t(capitalists));

	CHECK(world.get_pop_cash() == cash);
	const fixed_point_t cash_per_person = world.find_pop("capitalists")->get_cash().get_copy_of_value() / capitalists;
	CHECK((cash_per_person - 100).abs() < 1);

	// The opinions of a pop always add up to its size
	for (std::string_view type : { "capitalists", "aristocrats" }) {
		fixed_point_t supporters = 0;
		for (const fixed_point_t supporters_of_ideology : world.find_pop(type)->get_supporter_equivalents_by_ideology()) {
			supporters += supporters_of_ideology;
		}
		CHECK((supporters - world.get_size(type)).abs() <= 1);
	}
}

TEST_CASE("Any pop which is rich enough can become capitalists, up to a limit", "[population][capitalists]") {
	CapitalistWorld world { NOBLES_AND_FARMERS, PLANNED };
	world.run_months(12);
	CHECK(world.find_pop("capitalists") == nullptr); // nobody is rich

	world.find_pop("farmers")->add_import_subsidies(10000000);
	world.run_months(36);
	CHECK(world.get_size("capitalists") == 1010);
	CHECK(world.get_size("aristocrats") == 1000);
	CHECK(world.get_population() == 101000);
}

TEST_CASE("Capitalists can appear in provinces with any number of pops", "[population][capitalists]") {
	// Pops are stored in blocks, and the first capitalist opens a new block when the last one is full
	for (size_t pop_count = 1; pop_count <= 80; ++pop_count) {
		CAPTURE(pop_count);
		memory::string pops;
		for (size_t index = 0; index < pop_count; ++index) {
			pops += "aristocrats = { culture = culture religion = faith size = 1000 } ";
		}
		CapitalistWorld world { pops, PLANNED };
		for (Pop& pop : world.province.get_mutable_pops()) {
			pop.add_import_subsidies(100000);
		}
		world.run_months(1);
		CHECK(world.province.get_pop_count() == pop_count + 1);
		CHECK(world.get_size("capitalists") > 0);
		CHECK(world.get_population() == static_cast<int64_t>(pop_count) * 1000);
	}
}

TEST_CASE("Aristocrats need less money than others and money speeds it up", "[population][capitalists]") {
	CapitalistWorld world { NOBLES_AND_FARMERS };
	PopType const& capitalists =
		*world.definitions->get_pop_manager().get_pop_type_by_identifier("capitalists");
	Pop const& aristocrats = *world.find_pop("aristocrats");
	Pop const& farmers = *world.find_pop("farmers");
	CHECK(calculate_monthly_promotion_share(aristocrats, capitalists, 29) == 0);
	CHECK(calculate_monthly_promotion_share(aristocrats, capitalists, 30) > 0);
	CHECK(calculate_monthly_promotion_share(farmers, capitalists, 89) == 0);
	CHECK(calculate_monthly_promotion_share(farmers, capitalists, 90) > 0);
	CHECK(
		calculate_monthly_promotion_share(aristocrats, capitalists, 60)
			> calculate_monthly_promotion_share(aristocrats, capitalists, 30)
	);
	CHECK(
		calculate_monthly_promotion_share(aristocrats, capitalists, 90)
			== calculate_monthly_promotion_share(aristocrats, capitalists, 9000)
	);
	CHECK(calculate_monthly_promotion_share(farmers, farmers.get_type(), 9000) == 0);
}

TEST_CASE("Capitalists build a factory and railroads with their own money", "[economy][capitalists]") {
	CapitalistWorld world { CAPITALISTS_AND_WORKERS };
	BuildingType const& steel_mill =
		*world.definitions->get_economy_manager().get_building_type_manager().get_building_type_by_identifier("steel_mill");
	CHECK_FALSE(world.state.can_build_factory(steel_mill, world.country));
	CHECK(world.state.can_build_factory(steel_mill, world.country, project_sponsor_t::CAPITALISTS));

	Pop& capitalists = *world.find_pop("capitalists");
	capitalists.add_import_subsidies(5000);
	const fixed_point_t cash = world.get_pop_cash();
	world.run_months(1);
	FactoryProducer const* const mill = world.state.get_factory(steel_mill);
	REQUIRE(mill != nullptr);
	CHECK(mill->building.get_sponsor() == project_sponsor_t::CAPITALISTS);
	// What they paid is in the factory and in the treasury, which hasn't bought anything as nobody sells iron
	const fixed_point_t paid = cash - world.get_pop_cash();
	CHECK(paid > 0);
	CHECK(world.country.get_cash_stockpile().load() + mill->get_budget() == paid);

	world.run_months(12, 1000);
	CHECK(mill->is_built());

	// Forts and naval bases are left to the government
	building_level_t railroad_level { 0 };
	for (BuildingInstance const& building : world.province.get_buildings()) {
		if (building.building_type.infrastructure > 0) {
			railroad_level = building.get_level();
		} else {
			CHECK(building.get_level() == building_level_t(0));
		}
	}
	CHECK(railroad_level > building_level_t(0));
	CHECK(world.country.get_cash_stockpile().load() >= 0);
	CHECK(capitalists.get_cash().get_copy_of_value() >= 0);
}

TEST_CASE("Capitalists keep what they need and respect planned economies", "[economy][capitalists]") {
	CapitalistWorld planned { CAPITALISTS_AND_WORKERS, PLANNED };
	planned.find_pop("capitalists")->add_import_subsidies(5000);
	const fixed_point_t cash = planned.get_pop_cash();
	planned.run_months(3, 1000);
	CHECK_FALSE(planned.is_capitalist_project_started());
	CHECK(planned.get_pop_cash() == cash);

	// A thousand capitalists need 5000 x 30 / 200 = 750 for a month
	CapitalistWorld poor { CAPITALISTS_AND_WORKERS };
	Pop& capitalists = *poor.find_pop("capitalists");
	capitalists.add_import_subsidies(700 - capitalists.get_cash().get_copy_of_value());
	poor.run_months(3, 1000);
	CHECK_FALSE(poor.is_capitalist_project_started());
	CHECK(capitalists.get_cash().get_copy_of_value() == 700);
}

TEST_CASE("Capitalists save up for something they can't afford yet", "[economy][capitalists]") {
	CapitalistWorld world { CAPITALISTS_AND_WORKERS };
	Pop& capitalists = *world.find_pop("capitalists");
	// They keep 750 and nothing costs less than 1
	capitalists.add_import_subsidies(750 - capitalists.get_cash().get_copy_of_value() + fixed_point_t::_0_50);
	world.run_months(1);
	CHECK_FALSE(world.is_capitalist_project_started());
	CHECK(capitalists.get_cash().get_copy_of_value() == 750);
	CHECK(capitalists.get_savings() == fixed_point_t::_0_50);

	capitalists.add_import_subsidies(1);
	world.run_months(1);
	CHECK(world.is_capitalist_project_started());
	CHECK(capitalists.get_savings() < 1);
}

TEST_CASE("Rich landowners buy shares when there are capitalists", "[economy][capitalists]") {
	static constexpr std::string_view POPS =
		"craftsmen = { culture = culture religion = faith size = 3000 } "
		"aristocrats = { culture = culture religion = faith size = 1000 } ";
	const memory::string with_capitalist =
		memory::string { POPS } + "capitalists = { culture = culture religion = faith size = 10 }";

	CapitalistWorld world { with_capitalist };
	world.find_pop("aristocrats")->add_import_subsidies(5000);
	const fixed_point_t money = world.get_pop_cash() + world.country.get_cash_stockpile().load();
	world.run_months(1);
	FactoryProducer const* const mill = world.state.get_factories().empty() ? nullptr : world.state.get_factories()[0].get();
	REQUIRE(mill != nullptr);
	CHECK(mill->building.get_sponsor() == project_sponsor_t::CAPITALISTS);
	CHECK(world.get_pop_cash() + world.country.get_cash_stockpile().load() + mill->get_budget() == money);
	CHECK(world.find_pop("aristocrats")->get_cash().get_copy_of_value() > 2000);

	CapitalistWorld planned { with_capitalist, PLANNED };
	planned.find_pop("aristocrats")->add_import_subsidies(5000);
	planned.run_months(2);
	CHECK(planned.find_pop("aristocrats")->get_savings() == 0);
	CHECK_FALSE(planned.is_capitalist_project_started());
}

TEST_CASE("Capitalists accept a factory which is partly empty at first", "[economy][capitalists]") {
	const auto has_factory_project = [](std::string_view pops, const project_sponsor_t sponsor) -> bool {
		CapitalistWorld world { pops, sponsor == project_sponsor_t::CAPITALISTS ? LAISSEZ_FAIRE : PLANNED };
		return find_best_factory_project(
			world.country, 1000000, world.definitions->get_economy_manager().get_building_type_manager(),
			world.instance->get_market_instance(), sponsor
		).has_value();
	};
	// A steel mill has 1000 workers
	static constexpr std::string_view FEW = "craftsmen = { culture = culture religion = faith size = 300 }";
	static constexpr std::string_view TOO_FEW = "craftsmen = { culture = culture religion = faith size = 100 }";
	CHECK(has_factory_project(FEW, project_sponsor_t::CAPITALISTS));
	CHECK_FALSE(has_factory_project(FEW, project_sponsor_t::GOVERNMENT));
	CHECK_FALSE(has_factory_project(TOO_FEW, project_sponsor_t::CAPITALISTS));
}
