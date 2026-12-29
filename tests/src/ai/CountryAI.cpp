#include "openvic-simulation/ai/CountryAI.hpp"

#include <cstdint>
#include <limits>

#include <snitch/snitch_macros_check.hpp>
#include <snitch/snitch_macros_test_case.hpp>

using namespace OpenVic;

static fixed_point_t get_weight(
	ai_personality_t const& personality, ai_situation_t const& situation, const ai_goal_t goal
) {
	return calculate_ai_goal_weights(personality, situation)[static_cast<std::size_t>(goal)];
}

TEST_CASE("AI personalities are in range, repeatable and varied", "[ai][ai-personality]") {
	bool is_varied = false;
	const ai_personality_t first = ai_personality_t::generate(0);
	for (std::uint64_t seed = 0; seed < 300; ++seed) {
		const ai_personality_t personality = ai_personality_t::generate(seed);
		for (const fixed_point_t trait : {
			personality.ambition, personality.militarism, personality.curiosity, personality.compassion, personality.thrift
		}) {
			CHECK(trait >= 0);
			CHECK(trait <= 1);
		}
		CHECK(personality.militarism == ai_personality_t::generate(seed).militarism);
		is_varied |= personality.militarism != first.militarism;
	}
	CHECK(is_varied);
}

TEST_CASE("AI goals follow personality and situation", "[ai][ai-goal]") {
	const ai_personality_t nobody {};
	ai_personality_t warlord {};
	warlord.militarism = 1;

	ai_situation_t peace {};
	peace.military_power = 10;
	peace.strongest_neighbour_military_power = 10;
	ai_situation_t threatened = peace;
	threatened.strongest_neighbour_military_power = 16;
	ai_situation_t war = peace;
	war.is_at_war = true;
	ai_situation_t broke = peace;
	broke.austerity = 1;

	using enum ai_goal_t;
	CHECK(get_weight(warlord, peace, MILITARY) > get_weight(nobody, peace, MILITARY));
	CHECK(get_weight(nobody, threatened, MILITARY) > get_weight(nobody, peace, MILITARY));
	CHECK(get_weight(nobody, war, MILITARY) > get_weight(nobody, threatened, MILITARY));
	CHECK(get_weight(nobody, broke, SAVINGS) > get_weight(nobody, peace, SAVINGS));

	// The extremes of the random range must still give a valid goal
	CHECK(choose_ai_goal(nobody, peace, 0) == AI_GOALS.front());
	CHECK(choose_ai_goal(nobody, peace, std::numeric_limits<std::uint32_t>::max()) == AI_GOALS.back());
}

TEST_CASE("AI austerity reacts to money", "[ai][ai-austerity]") {
	const fixed_point_t half = fixed_point_t::_0_50;
	const auto finances = [](const int32_t cash, const int32_t balance, const int32_t spending, const bool cut) -> ai_finances_t {
		return { cash, balance, spending, cut };
	};

	CHECK(calculate_ai_austerity(half, finances(1000, -10, 10, false)) > half);
	CHECK(calculate_ai_austerity(half, finances(0, 0, 10, true)) > half);
	CHECK(calculate_ai_austerity(half, finances(1000, 5, 10, false)) < half);
	// Losing money slowly with some savings is neither worrying nor comfortable
	CHECK(calculate_ai_austerity(half, finances(1000, -3, 10, false)) == half);
	// Without savings a small surplus isn't enough to relax
	CHECK(calculate_ai_austerity(half, finances(100, 5, 10, false)) == half);

	CHECK(calculate_ai_austerity(1, finances(0, 0, 10, true)) == 1);
	CHECK(calculate_ai_austerity(0, finances(1000, 5, 10, false)) == 0);
}

TEST_CASE("AI budgets stay in range and follow the goal", "[ai][ai-budget]") {
	for (const ai_goal_t goal : AI_GOALS) {
		for (const fixed_point_t austerity : { fixed_point_t::_0, fixed_point_t::_0_50, fixed_point_t::_1 }) {
			const ai_budget_t budget = calculate_ai_budget(goal, austerity, false);
			for (const fixed_point_t slider : {
				budget.tax, budget.education, budget.administration, budget.military, budget.social
			}) {
				CHECK(slider >= 0);
				CHECK(slider <= 1);
			}
		}
		const ai_budget_t relaxed = calculate_ai_budget(goal, 0, false);
		const ai_budget_t austere = calculate_ai_budget(goal, 1, false);
		CHECK(austere.tax > relaxed.tax);
		CHECK(austere.education < relaxed.education);
		CHECK(austere.military < relaxed.military);
		CHECK(calculate_ai_budget(goal, 1, true).military > austere.military);
	}
	CHECK(
		calculate_ai_budget(ai_goal_t::MILITARY, 0, false).military > calculate_ai_budget(ai_goal_t::INDUSTRY, 0, false).military
	);
}

TEST_CASE("AI technology weights favour the goal", "[ai][ai-research]") {
	using enum ai_goal_t;
	CHECK(calculate_ai_technology_weight(MILITARY, "army_tech", 1) > calculate_ai_technology_weight(MILITARY, "culture_tech", 1));
	CHECK(calculate_ai_technology_weight(LEARNING, "culture_tech", 1) > calculate_ai_technology_weight(LEARNING, "army_tech", 1));
	CHECK(calculate_ai_technology_weight(BALANCED, "army_tech", 1) == calculate_ai_technology_weight(BALANCED, "culture_tech", 1));
	// Missing or huge weights in mods
	CHECK(calculate_ai_technology_weight(BALANCED, "army_tech", 0) > 0);
	CHECK(calculate_ai_technology_weight(MILITARY, "army_tech", 30000) == 100);
}
