#include "openvic-simulation/country/CountryInstance.hpp"
#include "openvic-simulation/InstanceManager.hpp"

#include "TestWorld.hpp"

#include <snitch/snitch_macros_check.hpp>
#include <snitch/snitch_macros_test_case.hpp>

using namespace OpenVic;

TEST_CASE("AI runs every AI country and leaves the player alone", "[ai][ai-manager]") {
	TestWorld world;
	CountryInstance& rebels = world.get_country(0);
	CountryInstance& player = world.get_country(1);
	player.set_ai(false);
	const fixed_point_t player_education = player.get_education_spending_slider_value().get_value_untracked();

	world.instance->force_tick_and_update();

	size_t goal_count[AI_GOAL_COUNT] {};
	for (uint32_t index = 2; index < TestWorld::COUNTRY_COUNT; ++index) {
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

	// A year with every monthly update
	for (size_t day = 0; day < 365; ++day) {
		world.instance->force_tick_and_update();
	}

	size_t building_levels = 0;
	for (uint32_t index = 2; index < TestWorld::COUNTRY_COUNT; ++index) {
		building_levels += TestWorld::count_building_levels(world.get_country(index));
	}
	CHECK(building_levels > 0);

	for (CountryInstance* country : { &rebels, &player }) {
		CHECK(TestWorld::count_building_levels(*country) == 0);
		CHECK(country->get_current_research_untracked() == nullptr);
		CHECK(country->get_education_spending_slider_value().get_value_untracked() == player_education);
		CHECK(country->get_ai_state().next_goal_choice == Date {});
	}
}

TEST_CASE("A goal can be set from outside and is kept for a year", "[ai][ai-manager]") {
	TestWorld world;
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
