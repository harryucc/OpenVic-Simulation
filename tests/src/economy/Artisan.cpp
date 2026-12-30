#include "openvic-simulation/country/CountryInstance.hpp"
#include "openvic-simulation/economy/trading/BuyUpToOrder.hpp"
#include "openvic-simulation/InstanceManager.hpp"
#include "openvic-simulation/population/Pop.hpp"

#include "World.hpp"
#include <snitch/snitch_macros_check.hpp>
#include <snitch/snitch_macros_test_case.hpp>

using namespace OpenVic;
using OpenVic::testing::World;

namespace {
	// Artisans who turn iron into steel, in a world which sells iron and buys steel
	struct ArtisanWorld : World {
		CountryInstance& country = get_country(1);
		Pop& artisans = *(*country.get_owned_provinces().begin())->get_mutable_pops().begin();
		fixed_point_t money_from_iron, money_for_steel;

		ArtisanWorld() : World { history_t {
			"civilized = yes ruling_party = planned_economy", "",
			"artisans = { culture = culture religion = faith size = 10000 }"
		} } {
			for (CountryInstance& other : instance->get_country_instance_manager().get_country_instances()) {
				other.set_ai(false);
			}
			instance->force_tick_and_update();
			artisans.add_import_subsidies(1000);
		}

		void trade_and_tick() {
			MarketInstance& market = instance->get_market_instance();
			memory::vector<fixed_point_t> reusable_vector;
			market.place_market_sell_order(
				{
					get_iron().index, std::nullopt, 1000, this,
					[](void* world, SellResult const& result, memory::vector<fixed_point_t>&) -> void {
						static_cast<ArtisanWorld*>(world)->money_from_iron += result.money_gained;
					}
				},
				reusable_vector
			);
			GoodDefinition const& steel =
				definitions->get_economy_manager().get_good_definition_manager().get_good_definitions().back();
			market.place_buy_up_to_order({
				steel.index, std::nullopt, 1000, 100000, this,
				[](void* const world, BuyResult const& result) -> void {
					static_cast<ArtisanWorld*>(world)->money_for_steel += result.money_spent_total;
				}
			});
			instance->force_tick_and_update();
		}

		fixed_point_t get_money() {
			fixed_point_t money = country.get_cash_stockpile().load();
			for (Pop const& pop : artisans.get_location().get_mutable_pops()) {
				money += pop.get_cash().get_copy_of_value();
			}
			return money;
		}
	};
}

TEST_CASE("Artisans earn exactly what their customers pay", "[economy][artisan]") {
	ArtisanWorld world;
	const fixed_point_t money_at_start = world.get_money();
	for (size_t day = 0; day < 20; ++day) {
		world.trade_and_tick();
	}
	CHECK(world.money_for_steel > world.money_from_iron);
	CHECK(world.money_from_iron > 0);
	CHECK((world.get_money() - (money_at_start + world.money_for_steel - world.money_from_iron)).abs() < fixed_point_t(1) / 10);
	// The profit, without what the inputs cost
	CHECK(world.artisans.get_income() > 0);
	CHECK(world.artisans.get_income() < world.money_for_steel / 20);
}
