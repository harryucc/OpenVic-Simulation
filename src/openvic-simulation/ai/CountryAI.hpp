#pragma once

#include <array>
#include <cstdint>
#include <string_view>

#include "openvic-simulation/ai/AIGoal.hpp"
#include "openvic-simulation/core/object/Date.hpp"
#include "openvic-simulation/core/object/FixedPoint.hpp"
#include "openvic-simulation/types/TypedIndices.hpp"

namespace OpenVic {
	// How strongly a country's leadership leans towards each kind of goal, every trait is in the range [0, 1].
	// Generated for now, but leaders could provide these instead.
	struct ai_personality_t {
		fixed_point_t ambition;   // INDUSTRY
		fixed_point_t militarism; // MILITARY
		fixed_point_t curiosity;  // LEARNING
		fixed_point_t compassion; // WELFARE
		fixed_point_t thrift;     // SAVINGS

		static ai_personality_t generate(std::uint64_t seed);
	};

	// Everything needed to pick a goal, copied out of the simulation so that it can be used on any thread.
	struct ai_situation_t {
		ai_goal_t current_goal = ai_goal_t::BALANCED;
		fixed_point_t austerity;
		fixed_point_t literacy;
		fixed_point_t military_power;
		fixed_point_t strongest_neighbour_military_power;
		bool is_at_war = false;
	};

	struct ai_finances_t {
		fixed_point_t cash;
		fixed_point_t average_daily_balance;
		fixed_point_t daily_spending;
		bool was_spending_cut = false; // There wasn't enough cash to pay for everything yesterday
	};

	// Positions of the budget sliders, as a proportion of their allowed range.
	struct ai_budget_t {
		fixed_point_t tax, education, administration, military, social;
	};

	struct CountryAIState {
		// Goals set by a game action last this long before the country picks a new one for itself, so a slow or broken
		// external decision maker never leaves a country without a goal.
		static constexpr int32_t GOAL_DURATION_DAYS = 360;

		ai_personality_t personality;
		ai_goal_t goal = ai_goal_t::BALANCED;
		// 0 is spending freely, 1 is raising as much money and spending as little as possible
		fixed_point_t austerity;
		Date next_goal_choice;
		Date next_research_choice;

		void set_goal(ai_goal_t new_goal, Date today);
	};

	// The weight of each goal, in the order of AI_GOALS.
	std::array<fixed_point_t, AI_GOAL_COUNT> calculate_ai_goal_weights(
		ai_personality_t const& personality, ai_situation_t const& situation
	);
	ai_goal_t choose_ai_goal(
		ai_personality_t const& personality, ai_situation_t const& situation, std::uint32_t random_value
	);
	fixed_point_t calculate_ai_austerity(fixed_point_t current_austerity, ai_finances_t const& finances);
	// Cash which can be spent on new construction, 0 if there is nothing to spare
	fixed_point_t calculate_ai_construction_budget(
		ai_finances_t const& finances, fixed_point_t outstanding_construction_cost
	);
	ai_budget_t calculate_ai_budget(ai_goal_t goal, fixed_point_t austerity, bool is_at_war);
	fixed_point_t calculate_ai_technology_weight(ai_goal_t goal, std::string_view folder_identifier, fixed_point_t base_weight);

	struct CountryInstance;
	struct GameActionManager;
	struct InstanceManager;

	// Runs every country with is_ai set. It only changes the simulation through the same game actions as the player.
	struct CountryAIManager {
	private:
		InstanceManager& instance_manager;
		GameActionManager const& game_action_manager;

		void update_goal(CountryInstance& country);
		void update_budget(CountryInstance& country) const;
		void update_research(CountryInstance& country) const;
		void update_construction(CountryInstance& country) const;
		// Returns false if there is no factory worth building or expanding
		bool try_build_factory(CountryInstance& country, fixed_point_t spare_cash) const;
		void update_leaders(CountryInstance& country) const;

	public:
		CountryAIManager(InstanceManager& new_instance_manager, GameActionManager const& new_game_action_manager);

		// Must run after buildings have ticked, so that finished construction isn't counted as ongoing
		void tick(Date today);
	};
}
