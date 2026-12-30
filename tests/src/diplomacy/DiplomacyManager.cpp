#include "openvic-simulation/diplomacy/DiplomacyManager.hpp"

#include "openvic-simulation/map/State.hpp"

#include "../military/WarWorld.hpp"

#include <snitch/snitch_macros_check.hpp>
#include <snitch/snitch_macros_test_case.hpp>

using namespace OpenVic;
using namespace OpenVic::testing;

using enum diplomatic_action_t;

namespace {
	// Country 1 deals with country 2, which is run by the AI
	struct DiplomacyWorld : WarWorld {
		CountryInstance& country = get_country(1);
		CountryInstance& target = get_country(2);
		DiplomacyManager& diplomacy = instance->get_diplomacy_manager();

		DiplomacyWorld() {
			target.set_ai(true);
			country.change_diplomatic_points(5);
		}

		void act(diplomatic_action_t action) {
			order<diplomatic_action_argument_t>(country.index, target.index, action, country.index);
		}
		void propose(deal_t const& deal) {
			order<propose_deal_argument_t>(country.index, target.index, deal);
		}
		deal_evaluation_t evaluate(deal_t const& deal) const {
			return diplomacy.evaluate_deal(country, target, deal);
		}
		deal_item_t state_item(uint32_t province) {
			return { deal_item_type_t::STATE, 0, get_province(province).index };
		}
	};

	constexpr deal_item_t money(int32_t amount) {
		return { deal_item_type_t::MONEY, amount };
	}
	constexpr deal_item_t loan(int32_t amount) {
		return { deal_item_type_t::LOAN, amount };
	}
	constexpr deal_item_t ACCESS { deal_item_type_t::MILITARY_ACCESS };
	constexpr deal_item_t ALLIANCE { deal_item_type_t::ALLIANCE };
}

TEST_CASE("Diplomatic actions cost points and change relations", "[diplomacy]") {
	DiplomacyWorld world;
	world.act(INCREASE_RELATIONS);
	CHECK(world.country.get_relations_with(world.target) == 25);
	CHECK(world.country.get_diplomatic_points() == 4);

	world.country.change_diplomatic_points(-4);
	world.act(INCREASE_RELATIONS);
	CHECK(world.country.get_relations_with(world.target) == 25);
}

TEST_CASE("AI countries only ally with those they like", "[diplomacy]") {
	DiplomacyWorld world;
	CHECK(world.diplomacy.get_obstacle(FORM_ALLIANCE, world.country, world.target, nullptr) == diplomatic_obstacle_t::REFUSED);
	world.act(FORM_ALLIANCE);
	CHECK_FALSE(world.country.has_alliance_with(world.target));

	world.target.change_relations_with(world.country, 100);
	world.act(FORM_ALLIANCE);
	CHECK(world.country.has_alliance_with(world.target));

	world.act(END_ALLIANCE);
	CHECK_FALSE(world.country.has_alliance_with(world.target));
}

TEST_CASE("Military access lets armies in until there is a war", "[diplomacy]") {
	DiplomacyWorld world;
	ArmyInstance& army = world.add_army(1, 3, { "infantry" });
	world.move(army, 4);
	CHECK_FALSE(army.is_moving());

	world.target.change_relations_with(world.country, 100);
	world.act(ASK_MILITARY_ACCESS);
	CHECK(world.country.has_military_access_to(world.target));
	CHECK_FALSE(world.target.has_military_access_to(world.country));
	world.move(army, 4);
	CHECK(army.is_moving());

	world.order<declare_war_argument_t>(
		world.country.index, world.target.index, war_demand_t::HUMILIATE, province_index_t {}
	);
	world.pass_days(1);
	CHECK_FALSE(world.country.has_military_access_to(world.target));
}

TEST_CASE("Something in return can make an AI country agree", "[diplomacy][deal]") {
	DiplomacyWorld world;
	world.country.add_to_cash_stockpile(100000);
	deal_t deal;
	deal.wanted[0] = ACCESS;
	const deal_evaluation_t evaluation = world.evaluate(deal);
	CHECK(evaluation.answer == deal_answer_t::TOO_LITTLE);
	CHECK(evaluation.missing_money > 0);

	deal.given[0] = { deal_item_type_t::MONEY, evaluation.missing_money - 1 };
	CHECK(world.evaluate(deal).answer == deal_answer_t::TOO_LITTLE);
	deal.given[0].amount = evaluation.missing_money;
	CHECK(world.evaluate(deal).answer == deal_answer_t::ACCEPTED);

	const fixed_point_t old_cash = world.target.get_cash_stockpile().load();
	world.propose(deal);
	CHECK(world.country.has_military_access_to(world.target));
	CHECK(world.target.get_cash_stockpile().load() == old_cash + evaluation.missing_money);
	CHECK(world.country.get_cash_stockpile().load() == 100000 - evaluation.missing_money);
}

TEST_CASE("Deals that aren't possible are refused", "[diplomacy][deal]") {
	DiplomacyWorld world;
	deal_t deal;
	CHECK(world.evaluate(deal).answer == deal_answer_t::INVALID);

	deal.given[0] = money(100);
	CHECK(world.evaluate(deal).answer == deal_answer_t::SENDER_CANT_PAY);
	deal.given[0] = {};
	deal.wanted[0] = money(100);
	CHECK(world.evaluate(deal).answer == deal_answer_t::RECEIVER_CANT_PAY);
	deal.wanted[0] = money(-100);
	CHECK(world.evaluate(deal).answer == deal_answer_t::INVALID);
	// Their only state, and one that belongs to somebody else
	deal.wanted[0] = world.state_item(4);
	CHECK(world.evaluate(deal).answer == deal_answer_t::INVALID);
	deal.wanted[0] = world.state_item(5);
	CHECK(world.evaluate(deal).answer == deal_answer_t::INVALID);
	// Twice the same state
	deal.wanted[0] = {};
	deal.given[0] = world.state_item(2);
	deal.given[1] = world.state_item(3);
	CHECK(world.evaluate(deal).answer == deal_answer_t::INVALID);

	deal = {};
	deal.wanted[0] = ALLIANCE;
	world.target.change_relations_with(world.country, -60);
	CHECK(world.evaluate(deal).answer == deal_answer_t::RELATIONS_TOO_BAD);

	world.target.set_ai(false);
	CHECK(world.evaluate(deal).answer == deal_answer_t::ASK_THE_PLAYER);
}

TEST_CASE("A state can be given for military access", "[diplomacy][deal]") {
	DiplomacyWorld world;
	world.add_soldiers(3, "native", 30000);
	world.pass_days(1);
	// The state of provinces 2 and 3
	deal_t deal;
	deal.given[0] = world.state_item(3);
	deal.wanted[0] = ACCESS;
	REQUIRE(world.evaluate(deal).answer == deal_answer_t::ACCEPTED);
	world.propose(deal);
	CHECK(world.get_province(2).get_owner() == &world.target);
	CHECK(world.get_province(3).get_owner() == &world.target);
	CHECK(world.get_province(3).get_controller() == &world.target);
	CHECK(world.get_province(1).get_owner() == &world.country);
	CHECK(world.country.has_military_access_to(world.target));
}

TEST_CASE("Loans are paid back with interest", "[diplomacy][deal]") {
	DiplomacyWorld world;
	world.target.add_to_cash_stockpile(10000);
	deal_t deal;
	deal.wanted[0] = loan(100);
	// Strangers want more than the interest
	CHECK(world.evaluate(deal).answer == deal_answer_t::TOO_LITTLE);

	world.target.change_relations_with(world.country, 100);
	REQUIRE(world.evaluate(deal).answer == deal_answer_t::ACCEPTED);
	world.propose(deal);
	CHECK(world.country.get_cash_stockpile().load() == 100);
	REQUIRE(world.diplomacy.get_loans().size() == 1);
	CHECK(world.diplomacy.get_debt(world.country) == 125);

	world.pass_days(10);
	const fixed_point_t debt = world.diplomacy.get_debt(world.country);
	CHECK(debt < 125);
	CHECK(debt > 124);

	world.country.add_to_cash_stockpile(1000);
	world.order<repay_loans_argument_t>(world.country.index, world.target.index);
	CHECK(world.diplomacy.get_loans().empty());
	CHECK(world.target.get_cash_stockpile().load() > 10024);

	// More than the country could ever pay back
	deal.wanted[0] = loan(9000);
	CHECK(world.evaluate(deal).answer == deal_answer_t::TOO_MUCH_DEBT);
}

TEST_CASE("Who doesn't pay back loses friends", "[diplomacy][deal]") {
	DiplomacyWorld world;
	world.target.add_to_cash_stockpile(10000);
	world.target.change_relations_with(world.country, 100);
	deal_t deal;
	deal.wanted[0] = loan(100);
	world.propose(deal);
	world.country.add_to_cash_stockpile(-world.country.get_cash_stockpile().load());
	const int32_t relation = world.country.get_relations_with(world.target);
	world.pass_days(31);
	CHECK(world.country.get_relations_with(world.target) == relation - 10);
	CHECK(world.country.get_cash_stockpile().load() == 0);
}

TEST_CASE("Allies can be called into a war and commanded", "[diplomacy]") {
	DiplomacyWorld world;
	CountryInstance& enemy = world.get_country(3);
	world.order<declare_war_argument_t>(world.country.index, enemy.index, war_demand_t::HUMILIATE, province_index_t {});
	world.country.set_alliance_with(world.target, true);
	CHECK(world.diplomacy.get_obstacle(COMMAND_UNITS, world.country, world.target, nullptr)
		== diplomatic_obstacle_t::NO_COMMON_WAR);

	world.act(CALL_ALLY);
	CHECK(world.target.is_at_war_with(enemy));
	CHECK(world.target.is_war_ally_of(world.country));
	CHECK(world.diplomacy.get_obstacle(CALL_ALLY, world.country, world.target, nullptr)
		== diplomatic_obstacle_t::NO_COMMON_WAR);

	world.act(COMMAND_UNITS);
	CHECK(world.country.is_commanding_units(world.target));
	world.order<offer_peace_argument_t>(
		world.country.index, world.instance->get_war_manager().get_wars().front().get_id(), enemy.index,
		peace_terms_t::WHITE_PEACE
	);
	world.order<answer_peace_offer_argument_t>(
		enemy.index, world.instance->get_war_manager().get_wars().front().get_id(), world.country.index, true
	);
	REQUIRE(world.instance->get_war_manager().get_wars().empty());
	world.pass_days(31);
	CHECK_FALSE(world.country.is_commanding_units(world.target));
}

TEST_CASE("A justified war costs no infamy", "[diplomacy]") {
	DiplomacyWorld world;
	WarManager const& wars = world.instance->get_war_manager();
	const State* const state = world.get_province(5).get_state();
	CountryInstance& enemy = world.get_country(3);
	REQUIRE(wars.get_infamy_cost(world.country, enemy, war_demand_t::TAKE_STATE, state) == 5);

	world.order<start_justification_argument_t>(
		world.country.index, enemy.index, war_demand_t::TAKE_STATE, world.get_province(5).index
	);
	REQUIRE(world.diplomacy.get_justifications().size() == 1);
	CHECK(world.diplomacy.get_justification_days() == 100);
	world.pass_days(50);
	CHECK(wars.get_infamy_cost(world.country, enemy, war_demand_t::TAKE_STATE, state) == 5);
	world.pass_days(51);
	CHECK(wars.get_infamy_cost(world.country, enemy, war_demand_t::TAKE_STATE, state) == 0);
	CHECK(wars.get_infamy_cost(
		world.country, enemy, war_demand_t::TAKE_STATE, world.get_province(6).get_state()
	) == 5);

	world.pass_days(WarJustification::VALID_DAYS);
	CHECK(world.diplomacy.get_justifications().empty());
}

TEST_CASE("Only great powers have influence", "[diplomacy]") {
	DiplomacyWorld world;
	CHECK(world.diplomacy.get_obstacle(ADD_TO_SPHERE, world.country, world.target, nullptr)
		== diplomatic_obstacle_t::NOT_GREAT_POWER);
	CHECK(world.diplomacy.get_influence_gain(world.country, world.target) == 0);
}
