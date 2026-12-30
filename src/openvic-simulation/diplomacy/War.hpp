#pragma once

#include <functional>
#include <optional>
#include <utility>

#include "openvic-simulation/core/memory/Vector.hpp"
#include "openvic-simulation/core/object/Date.hpp"
#include "openvic-simulation/core/object/FixedPoint.hpp"
#include "openvic-simulation/diplomacy/WarDemand.hpp"
#include "openvic-simulation/types/UniqueId.hpp"
#include "openvic-simulation/utility/Getters.hpp"

namespace OpenVic {
	struct CountryInstance;
	struct DefinitionManager;
	struct DiplomacyDefines;
	struct InstanceManager;
	struct MilitaryDefines;
	struct ProvinceInstance;
	struct State;

	struct WarGoal {
		std::reference_wrapper<CountryInstance> owner;
		std::reference_wrapper<CountryInstance> target;
		war_demand_t demand;
		State const* state; // Only for TAKE_STATE
	};

	struct War {
		friend struct WarManager;

		using participants_t = memory::vector<std::reference_wrapper<CountryInstance>>;

	private:
		// The first of each side leads it and makes peace for everyone
		participants_t SPAN_PROPERTY(attackers);
		participants_t SPAN_PROPERTY(defenders);
		memory::vector<WarGoal> SPAN_PROPERTY(goals);
		// From -100, the defenders have won, to 100, the attackers have won
		fixed_point_t PROPERTY(score);
		// The part of it which comes from battles
		fixed_point_t PROPERTY(battle_score);
		unique_id_t PROPERTY(id);
		Date PROPERTY(start_date);

	public:
		War(unique_id_t new_id, Date new_start_date) : id { new_id }, start_date { new_start_date } {}

		bool is_attacker(CountryInstance const& country) const;
		bool is_defender(CountryInstance const& country) const;
		bool is_participant(CountryInstance const& country) const;
		bool is_leader(CountryInstance const& country) const;
		participants_t const& get_side_of(CountryInstance const& country) const;
		participants_t const& get_enemies_of(CountryInstance const& country) const;
		// The score as that participant sees it, positive if its side is winning
		fixed_point_t get_score_for(CountryInstance const& country) const;
	};

	// Waiting for the answer of a player, AI countries answer immediately
	struct PeaceOffer {
		unique_id_t war_id;
		std::reference_wrapper<CountryInstance> sender;
		std::reference_wrapper<CountryInstance> receiver;
		peace_terms_t terms;
		Date expiry_date;
	};

	// Declares and ends wars, and lets armies occupy enemy provinces
	struct WarManager {
	private:
		struct truce_t {
			CountryInstance const* first;
			CountryInstance const* second;
			Date end_date;
		};
		struct subject_t {
			CountryInstance* overlord;
			CountryInstance* subject;
		};

		InstanceManager& instance_manager;
		DiplomacyDefines const& diplomacy_defines;
		MilitaryDefines const& military_defines;

		unique_id_t last_war_id = 0;
		memory::vector<War> SPAN_PROPERTY(wars);
		memory::vector<PeaceOffer> SPAN_PROPERTY(peace_offers);
		memory::vector<truce_t> truces;
		memory::vector<subject_t> subjects;
		memory::vector<std::reference_wrapper<ProvinceInstance>> besieged_provinces;

		War* find_war(unique_id_t war_id);
		// Adds the country to the side of the given participant, with those who have to help it
		void join_war(War& war, CountryInstance& country, bool as_attacker, bool call_friends);
		void add_goal(War& war, WarGoal const& goal);
		// Works out again who is at war with whom, call after anyone joined or left a war
		void update_relationships();
		void update_score(War& war);

		void tick_sieges();
		void tick_ai(War& war);

		void carry_out(War const& war, WarGoal const& goal);
		// Ends the war, or only the part of the country which isn't a leader
		void make_peace(War& war, CountryInstance& sender, CountryInstance& receiver, peace_terms_t terms);
		void annex(CountryInstance& winner, CountryInstance& loser);

	public:
		WarManager(InstanceManager& new_instance_manager, DefinitionManager const& definition_manager);

		// Alliances, subjects and wars which exist at the start of the game
		void apply_history();
		void tick();
		// Call after anything besides a tick changed owners, controllers or wars
		void update_scores();
		// Points for the winner in the wars between both
		void add_battle_score(CountryInstance const& winner, CountryInstance const& loser, fixed_point_t points);

		War const* get_war(unique_id_t war_id) const;
		bool are_overlord_and_subject(CountryInstance const& first, CountryInstance const& second) const;
		// Whether they are at war with a friend of the other one, so that an alliance would make no sense
		bool are_enemies_of_friends(CountryInstance const& first, CountryInstance const& second) const;
		// Whether there is a war of the country's which the ally could still join
		bool can_call_ally(CountryInstance const& country, CountryInstance const& ally) const;
		void call_ally(CountryInstance& country, CountryInstance& ally);
		// Unset if there is no truce
		std::optional<Date> get_truce_end(CountryInstance const& first, CountryInstance const& second) const;

		war_obstacle_t get_demand_obstacle(
			CountryInstance const& country, CountryInstance const& target, war_demand_t demand, State const* state
		) const;
		// Land can only be claimed next to the country's own, or on the coast if the country has one too. This is only asked
		// when a goal is added, as countries keep their goals if they lose that land during the war.
		bool is_in_reach(
			CountryInstance const& country, CountryInstance const& target, war_demand_t demand, State const* state
		) const;
		// Whether the country could add this to its war goals
		war_obstacle_t get_goal_obstacle(
			CountryInstance const& country, CountryInstance const& target, war_demand_t demand, State const* state
		) const;
		war_obstacle_t get_war_obstacle(
			CountryInstance const& country, CountryInstance const& target, war_demand_t demand, State const* state
		) const;
		// What the country's infamy goes up by when it makes the demand, which includes breaking a truce if they aren't at war
		fixed_point_t get_infamy_cost(
			CountryInstance const& country, CountryInstance const& target, war_demand_t demand, State const* state
		) const;
		// The war score which it takes to get the demand
		fixed_point_t get_peace_cost(war_demand_t demand) const;

		bool declare_war(CountryInstance& country, CountryInstance& target, war_demand_t demand, State const* state);
		// For leaders of a war who want more
		bool add_war_goal(
			unique_id_t war_id, CountryInstance& country, CountryInstance& target, war_demand_t demand, State const* state
		);

		// How the war goes between both, as the sender sees it, -100 to 100
		fixed_point_t get_peace_score(War const& war, CountryInstance const& sender, CountryInstance const& receiver) const;
		// The war score which the sender needs for its terms
		fixed_point_t get_peace_cost(
			War const& war, CountryInstance const& sender, CountryInstance const& receiver, peace_terms_t terms
		) const;
		// Both have to be on different sides and one of them has to lead its side. Demands and concessions need war goals.
		bool can_offer_peace(
			War const& war, CountryInstance const& sender, CountryInstance const& receiver, peace_terms_t terms
		) const;
		bool would_ai_accept_peace(
			War const& war, CountryInstance const& sender, CountryInstance const& receiver, peace_terms_t terms
		) const;
		// AI countries answer immediately, players get a PeaceOffer, unless they have lost completely.
		// Returns whether anything changed.
		bool offer_peace(unique_id_t war_id, CountryInstance& sender, CountryInstance& receiver, peace_terms_t terms);
		bool answer_peace_offer(unique_id_t war_id, CountryInstance& sender, CountryInstance& receiver, bool accept);
	};
}
