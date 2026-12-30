#include "openvic-simulation/country/CountryInstance.hpp"
#include "openvic-simulation/InstanceManager.hpp"

#include "World.hpp"
#include <snitch/snitch_macros_check.hpp>
#include <snitch/snitch_macros_test_case.hpp>

using namespace OpenVic;
using OpenVic::testing::World;

TEST_CASE("AI runs every AI country and leaves the player alone", "[ai][ai-manager]") {
	World world;
	CountryInstance& rebels = world.get_country(0);
	CountryInstance& player = world.get_country(1);
	player.set_ai(false);
	const fixed_point_t player_education = player.get_education_spending_slider_value().get_value_untracked();

	world.instance->force_tick_and_update();

	size_t goal_count[AI_GOAL_COUNT] {};
	for (uint32_t index = 2; index < World::COUNTRY_COUNT; ++index) {
		CountryInstance& country = world.get_country(index);
		CHECK(country.get_current_research_untracked() != nullptr);
		CHECK(country.get_ai_state().next_goal_choice > world.instance->get_today());

		CountryAIState const& state = country.get_ai_state();
		CHECK(
			country.get_education_spending_slider_value().get_value_untracked()
			== calculate_ai_budget(state.goal, state.austerity, false).education
		);
		++goal_count[static_cast<size_t>(state.goal)];
	}
	size_t used_goals = 0;
	for (const size_t count : goal_count) {
		used_goals += count > 0;
	}
	CHECK(used_goals >= 4);

	// Nothing gets built without money
	for (size_t day = 0; day < 60; ++day) {
		world.tick_with_iron(1000);
	}
	for (uint32_t index = 2; index < World::COUNTRY_COUNT; ++index) {
		for (BuildingInstance const& building : (*world.get_country(index).get_owned_provinces().begin())->get_buildings()) {
			REQUIRE_FALSE(building.is_expansion_in_progress());
		}
		world.give_cash(world.get_country(index), 1000);
	}

	// A year with every monthly update
	for (size_t day = 0; day < 365; ++day) {
		world.tick_with_iron(1000);
	}

	size_t building_levels = 0;
	for (uint32_t index = 2; index < World::COUNTRY_COUNT; ++index) {
		building_levels += World::count_building_levels(world.get_country(index));
	}
	CHECK(building_levels > 0);
	for (uint32_t index = 2; index < World::COUNTRY_COUNT; ++index) {
		CHECK(world.get_country(index).get_cash_stockpile().load() > 900);
	}

	for (CountryInstance* country : { &rebels, &player }) {
		CHECK(World::count_building_levels(*country) == 0);
		CHECK(country->get_current_research_untracked() == nullptr);
		CHECK(country->get_education_spending_slider_value().get_value_untracked() == player_education);
		CHECK(country->get_ai_state().next_goal_choice == Date {});
	}
}

TEST_CASE("A goal can be set from outside and is kept for a year", "[ai][ai-manager]") {
	World world;
	const country_index_t index { 5 };
	CountryInstance& country = world.get_country(5);
	world.instance->force_tick_and_update();

	const ai_goal_t goal = country.get_ai_state().goal == ai_goal_t::WELFARE ? ai_goal_t::MILITARY : ai_goal_t::WELFARE;
	REQUIRE(world.instance->queue_game_action<set_ai_goal_argument_t>(index, goal));
	for (size_t day = 0; day < 300; ++day) {
		world.instance->force_tick_and_update();
		REQUIRE(country.get_ai_state().goal == goal);
	}
	CHECK(
		country.get_education_spending_slider_value().get_value_untracked()
		== calculate_ai_budget(goal, country.get_ai_state().austerity, false).education
	);
}

TEST_CASE("Changing relations is limited and affects opinions", "[CountryRelation]") {
	using CRM = CountryRelationManager;
	using enum CRM::OpinionType;

	World world;
	CountryInstance& country = world.get_country(1);
	CountryInstance& target = world.get_country(2);
	const auto change_relation = [&](const int64_t change) -> void {
		CHECK(world.instance->queue_game_action<change_relation_argument_t>(country.index, target.index, change));
		world.instance->force_tick_and_update();
	};

	change_relation(-15);
	CHECK(country.get_relations_with(target) == -15);
	CHECK(target.get_relations_with(country) == -15);
	CHECK(country.get_opinion_of(target) == Neutral);

	change_relation(-35);
	CHECK(country.get_opinion_of(target) == Opposed);
	// Only the country which was insulted changes its mind
	CHECK(target.get_opinion_of(country) == Neutral);

	change_relation(-1000);
	CHECK(country.get_relations_with(target) == CRM::MIN_RELATION);
	CHECK(country.get_opinion_of(target) == Hostile);

	change_relation(1000);
	CHECK(country.get_relations_with(target) == CRM::MAX_RELATION);
	CHECK(country.get_opinion_of(target) == Neutral);

	country.set_opinion_of(target, Sphere);
	change_relation(-1000);
	CHECK(country.get_opinion_of(target) == Sphere);
	CHECK(country.get_sphere_owner_untracked() == &target);
}
