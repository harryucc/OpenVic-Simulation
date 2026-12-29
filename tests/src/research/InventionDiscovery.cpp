#include "openvic-simulation/research/InventionDiscovery.hpp"

#include <algorithm>
#include <optional>
#include <string_view>

#include "openvic-simulation/country/CountryInstance.hpp"
#include "openvic-simulation/InstanceManager.hpp"

#include "World.hpp"

#include <snitch/snitch_macros_check.hpp>
#include <snitch/snitch_macros_test_case.hpp>

using namespace OpenVic;
using OpenVic::testing::World;

namespace {
	Invention const& get_invention(World const& world, std::string_view identifier) {
		Invention const* invention =
			world.definitions->get_research_manager().get_invention_manager().get_invention_by_identifier(identifier);
		REQUIRE(invention != nullptr);
		return *invention;
	}

	Technology const& get_technology(World const& world, std::string_view identifier) {
		TechnologyManager const& technology_manager = world.definitions->get_research_manager().get_technology_manager();
		Technology const* technology = technology_manager.get_technology_by_identifier(identifier);
		REQUIRE(technology != nullptr);
		return *technology;
	}

	size_t count_discoverers(World& world, Invention const& invention) {
		size_t count = 0;
		for (CountryInstance const& country : world.instance->get_country_instance_manager().get_country_instances()) {
			count += country.is_invention_unlocked(invention);
		}
		return count;
	}
}

TEST_CASE("Conditions are evaluated against the country", "[research][conditions]") {
	World world {
		std::nullopt,
		"tech = { limit = { army_tech_area_0 = 1 } chance = { base = 1 } } "
		"no_tech = { limit = { NOT = { army_tech_area_0 = 1 } } chance = { base = 1 } } "
		"both = { limit = { army_tech_area_0 = 1 culture_tech_area_0 = 1 } chance = { base = 1 } } "
		"either = { limit = { OR = { army_tech_area_0 = 1 culture_tech_area_0 = 1 } } chance = { base = 1 } } "
		"neither = { limit = { NOT = { army_tech_area_0 = 1 culture_tech_area_0 = 1 } } chance = { base = 1 } } "
		"chained = { limit = { invention = tech } chance = { base = 1 } } "
		"civilised = { limit = { civilized = yes war = no } chance = { base = 1 } } "
		"distant = { limit = { year = 1900 } chance = { base = 1 } } "
		"capital = { limit = { any_owned_province = { province_id = 6 } } chance = { base = 1 } } "
		"unknown = { limit = { blockade = 0.5 } chance = { base = 1 } } "
		"not_unknown = { limit = { NOT = { blockade = 0.5 } } chance = { base = 1 } } "
		"known_anyway = { limit = { OR = { blockade = 0.5 civilized = yes } } chance = { base = 1 } } "
	};
	CountryInstance& country = world.get_country(5);
	ConditionEvaluator::unsupported_conditions_t unsupported;
	const ConditionEvaluator evaluator { *world.instance, condition_scope_t::from_country(country), {}, &unsupported };
	const auto evaluate = [&world, &evaluator](std::string_view identifier) -> std::optional<bool> {
		return evaluator.evaluate(get_invention(world, identifier).get_limit());
	};

	CHECK(evaluate("tech") == false);
	CHECK(evaluate("no_tech") == true);
	CHECK(evaluate("either") == false);
	CHECK(evaluate("neither") == true);
	CHECK(evaluate("chained") == false);
	CHECK(evaluate("civilised") == true);
	CHECK(evaluate("distant") == false);
	CHECK(evaluate("capital") == true);
	CHECK(evaluate("unknown") == std::nullopt);
	CHECK(evaluate("not_unknown") == std::nullopt);
	CHECK(evaluate("known_anyway") == true);
	CHECK(unsupported.size() == 1);

	country.unlock_technology(get_technology(world, "army_tech_area_0"));
	CHECK(evaluate("tech") == true);
	CHECK(evaluate("no_tech") == false);
	CHECK(evaluate("both") == false);
	CHECK(evaluate("either") == true);
	CHECK(evaluate("neither") == false);

	country.unlock_technology(get_technology(world, "culture_tech_area_0"));
	CHECK(evaluate("both") == true);

	country.unlock_invention(get_invention(world, "tech"));
	CHECK(evaluate("chained") == true);
}

TEST_CASE("Invention chances add up and stay between 0 and 100", "[research][inventions]") {
	World world {
		std::nullopt,
		"helped = { limit = { } chance = { base = 2 modifier = { factor = 3 civilized = yes } "
		"modifier = { factor = 50 civilized = no } } } "
		"hindered = { limit = { } chance = { base = 2 modifier = { factor = -5 civilized = yes } } } "
		"certain = { limit = { } chance = { base = 80 modifier = { factor = 80 civilized = yes } } } "
	};
	const ConditionEvaluator evaluator { *world.instance, condition_scope_t::from_country(world.get_country(5)) };
	const auto get_chance = [&world, &evaluator](std::string_view identifier) -> fixed_point_t {
		return calculate_invention_status(evaluator, get_invention(world, identifier)).monthly_chance;
	};
	CHECK(get_chance("helped") == 5);
	CHECK(get_chance("hindered") == 0);
	CHECK(get_chance("certain") == 100);
}

TEST_CASE("Countries discover inventions once they are possible", "[research][inventions]") {
	World world {
		std::nullopt,
		"sure = { limit = { army_tech_area_0 = 1 } chance = { base = 100 } } "
		"likely = { limit = { } chance = { base = 50 } } "
		"impossible = { limit = { } chance = { base = 0 } } "
		"famous = { limit = { } chance = { base = 100 } effect = { shared_prestige = 10 } } "
	};
	Invention const& sure = get_invention(world, "sure");
	Invention const& likely = get_invention(world, "likely");
	CountryInstance& researcher = world.get_country(5);
	researcher.unlock_technology(get_technology(world, "army_tech_area_0"));

	// Nothing happens before the first day of a month
	while (!(world.instance->get_today() + Timespan { 1 }).is_month_start()) {
		world.instance->force_tick_and_update();
	}
	CHECK(count_discoverers(world, get_invention(world, "famous")) == 0);
	world.instance->force_tick_and_update();

	CHECK(researcher.is_invention_unlocked(sure));
	CHECK(count_discoverers(world, get_invention(world, "impossible")) == 0);
	// 40 countries, so this is 20 on average and always the same number as the random values are
	const size_t likely_count = count_discoverers(world, likely);
	CHECK(likely_count >= 10);
	CHECK(likely_count <= 30);

	// The rebels don't take part, so country 1 is first
	CHECK_FALSE(world.get_country(0).is_invention_unlocked(get_invention(world, "famous")));
	CHECK(world.get_country(1).get_prestige_untracked() == 10);
	CHECK(world.get_country(2).get_prestige_untracked() == 5);
	CHECK(world.get_country(40).get_prestige_untracked() == 1);

	const auto discoveries = researcher.get_invention_discoveries();
	REQUIRE(discoveries.size() >= 2);
	CHECK(discoveries.front().second == world.instance->get_today());
	CHECK(std::ranges::count_if(discoveries, [&sure](auto const& discovery) -> bool {
		return &discovery.first.get() == &sure;
	}) == 1);
}

TEST_CASE("Shared prestige is halved for each earlier discoverer", "[research][inventions]") {
	CHECK(calculate_shared_prestige(10, 0) == 10);
	CHECK(calculate_shared_prestige(10, 1) == 5);
	CHECK(calculate_shared_prestige(10, 3) == fixed_point_t(5) / 4);
	CHECK(calculate_shared_prestige(10, 30) == 1);
	CHECK(calculate_shared_prestige(fixed_point_t::_0_50, 3) == fixed_point_t::_0_50);
}
