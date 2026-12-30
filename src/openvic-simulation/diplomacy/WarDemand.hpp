#pragma once

#include <cstdint>

namespace OpenVic {
	// What a country fights for
	enum class war_demand_t : uint8_t {
		STATUS_QUO, // Only used by wars from the history files, for wargoals which can't be carried out yet
		HUMILIATE, // The loser loses prestige
		TAKE_STATE, // The winner gets a state of the loser
		ANNEX // The winner gets the whole country, which can only have one state left
	};

	// From the point of view of the country which sends the peace offer
	enum class peace_terms_t : uint8_t {
		DEMAND, // The receiver gives what the sender's side fights for
		WHITE_PEACE, // Nobody gets anything
		CONCEDE // The sender gives what the receiver's side fights for
	};

	// Why a war can't be declared or a demand can't be made
	enum class war_obstacle_t : uint8_t {
		NONE,
		NO_SUCH_COUNTRY, // One of them doesn't exist, or both are the same
		ALREADY_AT_WAR,
		ALLIED,
		OVERLORD_OR_SUBJECT,
		INVALID_DEMAND,
		OUT_OF_REACH // Neither at the border nor across the sea
	};
}
