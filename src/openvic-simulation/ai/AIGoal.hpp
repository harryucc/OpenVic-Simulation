#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace OpenVic {
	// The high-level aim of a country. Whatever makes the decisions (weighted random choice, a language model, a neural
	// network) only has to pick one of these, CountryAIManager turns it into taxes, spending, research and construction.
	enum struct ai_goal_t : uint8_t { BALANCED, INDUSTRY, MILITARY, LEARNING, WELFARE, SAVINGS };

	inline constexpr std::array AI_GOALS {
		ai_goal_t::BALANCED, ai_goal_t::INDUSTRY, ai_goal_t::MILITARY,
		ai_goal_t::LEARNING, ai_goal_t::WELFARE, ai_goal_t::SAVINGS
	};
	inline constexpr std::size_t AI_GOAL_COUNT = AI_GOALS.size();

	constexpr std::string_view get_ai_goal_identifier(const ai_goal_t goal) {
		switch (goal) {
			using enum ai_goal_t;
		case BALANCED: return "balanced";
		case INDUSTRY: return "industry";
		case MILITARY: return "military";
		case LEARNING: return "learning";
		case WELFARE:  return "welfare";
		case SAVINGS:  return "savings";
		}
		return "invalid";
	}
}
