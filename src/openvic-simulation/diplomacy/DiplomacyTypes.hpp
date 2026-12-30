#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include "openvic-simulation/core/object/FixedPoint.hpp"
#include "openvic-simulation/types/TypedIndices.hpp"

namespace OpenVic {
	// Things one country can do to another one. Those with a rival are about the influence of another great power on the
	// target. War, peace and deals with several parts have their own game actions.
	enum class diplomatic_action_t : uint8_t {
		FORM_ALLIANCE,
		END_ALLIANCE,
		CALL_ALLY, // Into every war of the country's which the ally isn't in yet
		ASK_MILITARY_ACCESS,
		END_ASKED_MILITARY_ACCESS,
		GIVE_MILITARY_ACCESS,
		END_GIVEN_MILITARY_ACCESS,
		INCREASE_RELATIONS,
		DECREASE_RELATIONS,
		GIVE_WAR_SUBSIDIES,
		END_WAR_SUBSIDIES,
		COMMAND_UNITS,
		END_COMMAND_UNITS,
		DISCREDIT, // Rival
		EXPEL_ADVISORS, // Rival
		BAN_EMBASSY, // Rival
		INCREASE_OPINION,
		DECREASE_OPINION, // Rival
		ADD_TO_SPHERE,
		REMOVE_FROM_SPHERE // The country's own sphere or that of any other great power
	};
	static constexpr size_t DIPLOMATIC_ACTION_COUNT = 20;

	constexpr bool needs_rival(diplomatic_action_t action) {
		using enum diplomatic_action_t;
		return action == DISCREDIT || action == EXPEL_ADVISORS || action == BAN_EMBASSY || action == DECREASE_OPINION;
	}

	// Why an action isn't possible
	enum class diplomatic_obstacle_t : uint8_t {
		NONE,
		NO_SUCH_COUNTRY,
		NOT_ENOUGH_POINTS,
		NOT_ENOUGH_INFLUENCE,
		NOT_GREAT_POWER, // The country has to be one
		TARGET_IS_GREAT_POWER,
		AT_WAR,
		ALREADY_DONE,
		NOTHING_TO_END,
		NO_COMMON_WAR,
		NOT_AT_WAR, // The target has to be
		OPINION_TOO_LOW,
		OPINION_AT_LIMIT,
		IN_OTHER_SPHERE,
		NOT_IN_SPHERE,
		NO_INFLUENCE_THERE, // The rival has none
		RELATIONS_AT_LIMIT,
		RELATIONS_TOO_GOOD,
		EMBASSY_BANNED,
		INVALID_DEMAND,
		REFUSED // The target doesn't want to
	};

	enum class deal_item_type_t : uint8_t {
		NONE,
		MONEY, // An amount now
		LOAN, // An amount now, which is paid back with interest
		STATE, // The state of a province
		MILITARY_ACCESS,
		ALLIANCE // For both, no matter who gives it
	};

	struct deal_item_t {
		deal_item_type_t type = deal_item_type_t::NONE;
		fixed_point_t amount = 0; // MONEY and LOAN
		province_index_t province {}; // STATE

		constexpr bool operator==(deal_item_t const&) const = default;
	};

	// What the country that proposes the deal gives and what it gets for it
	struct deal_t {
		static constexpr size_t MAX_ITEMS = 5;
		using items_t = std::array<deal_item_t, MAX_ITEMS>;

		items_t given {};
		items_t wanted {};

		constexpr bool operator==(deal_t const&) const = default;
	};

	enum class deal_answer_t : uint8_t {
		ACCEPTED,
		TOO_LITTLE, // They want more in return
		NEVER, // Nothing could make them agree to one of the items
		RELATIONS_TOO_BAD,
		AT_WAR,
		INVALID, // Not possible, for example someone else's land or something they already have
		SENDER_CANT_PAY,
		RECEIVER_CANT_PAY,
		TOO_MUCH_DEBT,
		NOT_ENOUGH_POINTS,
		ASK_THE_PLAYER // Only AI countries can answer by themselves
	};

	struct deal_evaluation_t {
		deal_answer_t answer = deal_answer_t::INVALID;
		// How much more money would make them agree, only for TOO_LITTLE
		fixed_point_t missing_money = 0;
	};
}
