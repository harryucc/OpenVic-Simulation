#pragma once

#include <cstdint>
#include <functional>

#include "openvic-simulation/core/memory/Vector.hpp"
#include "openvic-simulation/core/object/Date.hpp"
#include "openvic-simulation/core/object/FixedPoint.hpp"
#include "openvic-simulation/diplomacy/DiplomacyTypes.hpp"
#include "openvic-simulation/diplomacy/WarDemand.hpp"
#include "openvic-simulation/utility/Getters.hpp"

namespace OpenVic {
	struct CountryDefines;
	struct CountryInstance;
	struct DefinitionManager;
	struct DiplomacyDefines;
	struct InstanceManager;
	struct ModifierEffectCache;
	struct State;

	struct Loan {
		std::reference_wrapper<CountryInstance> lender;
		std::reference_wrapper<CountryInstance> borrower;
		fixed_point_t remaining; // Including the interest
		fixed_point_t daily_payment;
		int32_t missed_days = 0;
	};

	// A country which looks for a reason for a war. Once it's done, making the demand costs no infamy for a year.
	struct WarJustification {
		static constexpr int32_t VALID_DAYS = 365;

		std::reference_wrapper<CountryInstance> owner;
		std::reference_wrapper<CountryInstance> target;
		war_demand_t demand;
		State const* state;
		Date start_date;
		Date ready_date;
		bool is_discovered = false;

		bool is_ready(Date today) const {
			return today >= ready_date;
		}
	};

	// Everything between countries besides war: relations, treaties, influence of great powers, loans and deals
	struct DiplomacyManager {
		static constexpr int32_t MAX_DIPLOMATIC_POINTS = 9;
		static constexpr int32_t MAX_INFLUENCE_PRIORITY = 3;
		static constexpr int32_t LOAN_DAYS = 5 * 365;

		// What has to be paid back
		static constexpr fixed_point_t get_loan_repayment(fixed_point_t amount) {
			return amount + amount / 4;
		}

	private:
		InstanceManager& instance_manager;
		CountryDefines const& country_defines;
		DiplomacyDefines const& defines;
		ModifierEffectCache const& modifier_effect_cache;

		memory::vector<Loan> SPAN_PROPERTY(loans);
		memory::vector<WarJustification> SPAN_PROPERTY(justifications);

		fixed_point_t get_points_cost(diplomatic_action_t action) const;
		fixed_point_t get_relation_change(diplomatic_action_t action) const;
		// The deal which some actions are the same as, without items for the others
		static deal_t get_deal_of(diplomatic_action_t action);
		fixed_point_t get_points_cost(deal_t const& deal) const;

		State const* get_state(deal_item_t const& item) const;
		fixed_point_t get_state_value(CountryInstance const& country, State const& state, bool is_owner) const;
		// How much an alliance with other would be worth to an AI country, negative if it doesn't want one
		fixed_point_t get_alliance_value(CountryInstance const& country, CountryInstance const& other) const;
		// Whether giver could give all of it to receiver
		deal_answer_t check_items(
			CountryInstance const& giver, CountryInstance const& receiver, deal_t::items_t const& items
		) const;
		void hand_over(CountryInstance& giver, CountryInstance& receiver, deal_t::items_t const& items);

		void tick_influence(CountryInstance& country);
		void tick_loans();
		void tick_subsidies(CountryInstance& country);
		void tick_justifications();
		void end_broken_treaties(CountryInstance& country);

	public:
		DiplomacyManager(InstanceManager& new_instance_manager, DefinitionManager const& definition_manager);

		void setup_new_game();
		void tick();

		// About what the country earns per day, which all prices are based on
		fixed_point_t get_daily_revenue(CountryInstance const& country) const;
		fixed_point_t get_debt(CountryInstance const& country) const;
		fixed_point_t get_influence_cost(diplomatic_action_t action) const;
		fixed_point_t get_diplomatic_points_cost(diplomatic_action_t action) const {
			return get_points_cost(action);
		}
		// Per day, with the priorities as they are now
		fixed_point_t get_influence_gain(CountryInstance const& country, CountryInstance const& target) const;
		fixed_point_t get_daily_war_subsidy(CountryInstance const& country) const;

		// rival is only used by actions that need one
		diplomatic_obstacle_t get_obstacle(
			diplomatic_action_t action, CountryInstance const& country, CountryInstance const& target,
			CountryInstance const* rival
		) const;
		bool act(diplomatic_action_t action, CountryInstance& country, CountryInstance& target, CountryInstance* rival);
		bool set_influence_priority(CountryInstance& country, CountryInstance& target, uint8_t priority);

		// What an AI country would answer. The rules decide this, never a language model.
		deal_evaluation_t evaluate_deal(
			CountryInstance const& sender, CountryInstance const& receiver, deal_t const& deal
		) const;
		// Does it if they agree
		bool propose_deal(CountryInstance& sender, CountryInstance& receiver, deal_t const& deal);
		// As much as the borrower can afford. Returns false if there is nothing to repay or no money.
		bool repay_loans(CountryInstance& borrower, CountryInstance& lender);

		int32_t get_justification_days() const;
		diplomatic_obstacle_t get_justification_obstacle(
			CountryInstance const& country, CountryInstance const& target, war_demand_t demand, State const* state
		) const;
		bool start_justification(CountryInstance& country, CountryInstance& target, war_demand_t demand, State const* state);
		bool cancel_justification(CountryInstance& country, CountryInstance& target);
		bool is_justified(
			CountryInstance const& country, CountryInstance const& target, war_demand_t demand, State const* state
		) const;
	};
}
