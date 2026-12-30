#include "openvic-simulation/diplomacy/War.hpp"

#include "WarWorld.hpp"

#include <snitch/snitch_macros_check.hpp>
#include <snitch/snitch_macros_misc.hpp>
#include <snitch/snitch_macros_test_case.hpp>

using namespace OpenVic;
using namespace OpenVic::testing;

using enum war_demand_t;
using enum peace_terms_t;

namespace {
	struct PeaceWorld : WarWorld {
		WarManager& wars = instance->get_war_manager();

		PeaceWorld() {
			REQUIRE(get_state(1) != nullptr);
		}
		State const* get_state(uint32_t province) {
			return get_province(province).get_state();
		}
		void declare(uint32_t country, uint32_t target, war_demand_t demand, uint32_t province = 1) {
			order<declare_war_argument_t>(
				get_country(country).index, get_country(target).index, demand, get_province(province).index
			);
		}
		void offer(uint32_t sender, uint32_t receiver, peace_terms_t terms) {
			order<offer_peace_argument_t>(
				get_country(sender).index, wars.get_wars().front().get_id(), get_country(receiver).index, terms
			);
		}
		void occupy(uint32_t country, uint32_t province) {
			REQUIRE(get_province(province).set_controller(&get_country(country)));
			wars.update_scores();
		}
		uint32_t get_owner(uint32_t province) {
			return static_cast<uint32_t>(type_safe::get(get_province(province).get_owner()->index));
		}
		uint32_t get_controller(uint32_t province) {
			return static_cast<uint32_t>(type_safe::get(get_province(province).get_controller()->index));
		}
	};
}

TEST_CASE("Declaring war", "[war]") {
	PeaceWorld world;
	CountryInstance& one = world.get_country(1);
	CountryInstance& two = world.get_country(2);
	CountryInstance& three = world.get_country(3);

	// A country with one state can only be annexed, one with several only lose a state
	CHECK(world.wars.get_war_obstacle(one, one, ANNEX, nullptr) == war_obstacle_t::NO_SUCH_COUNTRY);
	CHECK(world.wars.get_war_obstacle(one, two, TAKE_STATE, world.get_state(4)) == war_obstacle_t::INVALID_DEMAND);
	CHECK(world.wars.get_war_obstacle(one, three, ANNEX, nullptr) == war_obstacle_t::INVALID_DEMAND);
	CHECK(world.wars.get_war_obstacle(one, three, TAKE_STATE, world.get_state(4)) == war_obstacle_t::INVALID_DEMAND);
	CHECK(world.wars.get_war_obstacle(one, three, TAKE_STATE, world.get_state(5)) == war_obstacle_t::NONE);

	world.declare(1, 2, ANNEX);
	REQUIRE(world.wars.get_wars().size() == 1);
	CHECK(one.is_at_war_with(two));
	CHECK(two.is_at_war_with(one));
	CHECK_FALSE(one.is_at_war_with(three));
	CHECK(one.get_infamy_untracked() == 10);
	CHECK(two.get_relations_with(one) < 0);
	CHECK(world.wars.get_war_obstacle(two, one, HUMILIATE, nullptr) == war_obstacle_t::ALREADY_AT_WAR);

	// The same war can't be declared again
	world.declare(1, 2, ANNEX);
	CHECK(world.wars.get_wars().size() == 1);
}

TEST_CASE("Allies join a war", "[war]") {
	PeaceWorld world;
	CountryInstance& one = world.get_country(1);
	CountryInstance& two = world.get_country(2);
	CountryInstance& three = world.get_country(3);
	two.set_alliance_with(three, true);

	SECTION("AI countries help") {
		three.set_ai(true);
		world.declare(1, 2, ANNEX);
		CHECK(three.is_at_war_with(one));
		CHECK(three.is_war_ally_of(two));
		CHECK(three.can_army_units_enter(two));
	}
	SECTION("Players choose themselves") {
		world.declare(1, 2, ANNEX);
		CHECK_FALSE(three.is_at_war_with(one));
	}
	SECTION("Nobody fights their friends") {
		three.set_ai(true);
		three.set_alliance_with(one, true);
		world.declare(1, 2, ANNEX);
		CHECK_FALSE(three.is_at_war());
	}
	SECTION("Allies can't attack each other") {
		CHECK(world.wars.get_war_obstacle(three, two, ANNEX, nullptr) == war_obstacle_t::ALLIED);
	}
}

TEST_CASE("Armies occupy enemy provinces", "[war]") {
	PeaceWorld world;
	world.declare(1, 2, ANNEX);
	ArmyInstance& army = world.add_army(1, 3, { "infantry" });
	world.move(army, 4);
	world.pass_days(5);
	REQUIRE(world.get_place(army) == 4);
	CHECK(world.get_province(4).get_siege_progress() > 0);
	CHECK(world.get_controller(4) == 2);

	SECTION("The province falls") {
		world.pass_days(40);
		CHECK(world.get_controller(4) == 1);
		CHECK(world.get_owner(4) == 2);
		CHECK(world.wars.get_wars().front().get_score() == 100);
	}
	SECTION("More brigades are faster") {
		world.add_army(1, 4, { "infantry", "infantry" });
		world.pass_days(20);
		CHECK(world.get_controller(4) == 1);
	}
	SECTION("Enemies in the province stop the siege") {
		world.add_army(2, 4, { "infantry" });
		const fixed_point_t progress = world.get_province(4).get_siege_progress();
		world.pass_days(10);
		CHECK(world.get_province(4).get_siege_progress() == progress);
	}
	SECTION("The garrison recovers") {
		world.move(army, 3);
		world.pass_days(10);
		CHECK(world.get_province(4).get_siege_progress() == 0);
	}
	SECTION("The owner takes it back") {
		world.pass_days(40);
		REQUIRE(world.get_controller(4) == 1);
		world.move(army, 3);
		world.pass_days(6);
		world.add_army(2, 4, { "infantry" });
		world.pass_days(41);
		CHECK(world.get_controller(4) == 2);
	}
}

TEST_CASE("Annexing a country", "[war]") {
	PeaceWorld world;
	world.get_country(2).set_ai(true);
	world.add_army(2, 4, { "infantry" });
	world.declare(1, 2, ANNEX);

	// Not without winning
	world.offer(1, 2, DEMAND);
	CHECK(world.wars.get_wars().size() == 1);

	world.occupy(1, 4);
	world.offer(1, 2, DEMAND);
	CHECK(world.wars.get_wars().empty());
	CHECK(world.get_owner(4) == 1);
	CHECK(world.get_controller(4) == 1);
	CHECK_FALSE(world.get_country(2).exists());
	CHECK(world.get_country(2).get_armies().empty());
	CHECK(world.get_province(4).get_armies().empty());
	CHECK_FALSE(world.get_country(1).is_at_war());
	world.pass_days(2);
	CHECK(world.get_state(4)->get_owner() == &world.get_country(1));
}

TEST_CASE("Peace between players", "[war]") {
	PeaceWorld world;
	CountryInstance& one = world.get_country(1);
	CountryInstance& three = world.get_country(3);
	world.declare(1, 3, TAKE_STATE, 5);
	world.occupy(1, 6);
	world.occupy(3, 1);
	const unique_id_t war_id = world.wars.get_wars().front().get_id();

	world.offer(1, 3, DEMAND);
	REQUIRE(world.wars.get_wars().size() == 1);
	REQUIRE(world.wars.get_peace_offers().size() == 1);
	const auto answer = [&](bool accept) -> void {
		world.order<answer_peace_offer_argument_t>(three.index, war_id, one.index, accept);
	};

	SECTION("Accepted") {
		answer(true);
		CHECK(world.wars.get_wars().empty());
		CHECK(world.get_owner(5) == 1);
		CHECK(world.get_owner(6) == 3);
		// Everything else is given back
		CHECK(world.get_controller(6) == 3);
		CHECK(world.get_controller(1) == 1);
		CHECK_FALSE(one.is_at_war());

		// Another war breaks the truce
		CHECK(world.wars.get_truce_end(one, three).has_value());
		const fixed_point_t infamy = one.get_infamy_untracked();
		world.pass_days(1);
		world.declare(1, 3, ANNEX);
		CHECK(one.is_at_war_with(three));
		CHECK(one.get_infamy_untracked() == infamy + 10);
		CHECK(one.get_prestige_untracked() == -7);
	}
	SECTION("Refused") {
		answer(false);
		CHECK(world.wars.get_wars().size() == 1);
		CHECK(world.wars.get_peace_offers().empty());
	}
	SECTION("Not answered") {
		world.pass_days(31);
		CHECK(world.wars.get_wars().size() == 1);
		CHECK(world.wars.get_peace_offers().empty());
	}
}

TEST_CASE("AI countries make peace", "[war]") {
	PeaceWorld world;
	world.get_country(3).set_ai(true);
	world.declare(1, 3, TAKE_STATE, 5);

	SECTION("They give up when they lose") {
		world.occupy(1, 5);
		world.occupy(1, 6);
		world.pass_days(31);
		REQUIRE(world.wars.get_peace_offers().size() == 1);
		CHECK(world.wars.get_peace_offers().front().terms == CONCEDE);
	}
	SECTION("They accept white peace only after a while") {
		War const& war = world.wars.get_wars().front();
		CHECK_FALSE(world.wars.would_ai_accept_peace(war, world.get_country(1), world.get_country(3), WHITE_PEACE));
		world.occupy(1, 5);
		CHECK(world.wars.would_ai_accept_peace(war, world.get_country(1), world.get_country(3), WHITE_PEACE));
	}
	SECTION("They get what they want when they win") {
		world.order<add_war_goal_argument_t>(
			world.get_country(3).index, world.wars.get_wars().front().get_id(), world.get_country(1).index, HUMILIATE,
			world.get_province(1).index
		);
		CHECK(world.wars.get_wars().front().get_goals().size() == 2);
		for (uint32_t province : { 1, 2, 3 }) {
			world.occupy(3, province);
		}
		world.pass_days(31);
		CHECK(world.wars.get_wars().empty());
		CHECK(world.get_country(1).get_prestige_untracked() == -5);
		CHECK(world.get_country(3).get_prestige_untracked() == 4);
	}
}

TEST_CASE("An ally makes a separate peace", "[war]") {
	PeaceWorld world;
	CountryInstance& one = world.get_country(1);
	CountryInstance& two = world.get_country(2);
	CountryInstance& three = world.get_country(3);
	three.set_ai(true);
	two.set_alliance_with(three, true);
	world.declare(1, 2, ANNEX);
	REQUIRE(three.is_at_war_with(one));

	world.occupy(1, 5);
	world.offer(1, 3, WHITE_PEACE);
	CHECK(world.wars.get_wars().size() == 1);
	CHECK_FALSE(three.is_at_war());
	CHECK(one.is_at_war_with(two));
	CHECK(world.get_controller(5) == 3);
}

TEST_CASE("States can only be claimed at the border or across the sea", "[war]") {
	PeaceWorld world;
	CountryInstance& one = world.get_country(1);
	CountryInstance& two = world.get_country(2);
	CountryInstance& three = world.get_country(3);
	const auto get_obstacle = [&world](
		CountryInstance& country, CountryInstance& target, uint32_t province
	) -> war_obstacle_t {
		return world.wars.get_war_obstacle(country, target, TAKE_STATE, world.get_state(province));
	};

	// 3 touches 6, and 1 touches both 5 and 6
	CHECK(get_obstacle(one, three, 5) == war_obstacle_t::NONE);
	CHECK(get_obstacle(one, three, 6) == war_obstacle_t::NONE);
	CHECK(get_obstacle(three, one, 1) == war_obstacle_t::NONE);
	// The state of 2 and 3 only needs one province at the border
	CHECK(get_obstacle(three, one, 2) == war_obstacle_t::NONE);
	CHECK(get_obstacle(two, one, 3) == war_obstacle_t::NONE);
	// Country 2 only touches 3, but both it and 1 have a coast
	CHECK(get_obstacle(two, one, 1) == war_obstacle_t::NONE);
	CHECK(get_obstacle(two, three, 5) == war_obstacle_t::OUT_OF_REACH);
	// Country 3 has none
	CHECK(world.wars.get_war_obstacle(three, two, ANNEX, nullptr) == war_obstacle_t::OUT_OF_REACH);
	CHECK(world.wars.get_war_obstacle(three, two, HUMILIATE, nullptr) == war_obstacle_t::NONE);

	world.declare(2, 3, TAKE_STATE, 5);
	CHECK(world.wars.get_wars().empty());

	// The same goes for goals which are added later
	world.declare(2, 3, HUMILIATE);
	REQUIRE(world.wars.get_wars().size() == 1);
	const unique_id_t war = world.wars.get_wars().front().get_id();
	world.order<add_war_goal_argument_t>(two.index, war, three.index, TAKE_STATE, world.get_province(5).index);
	CHECK(world.wars.get_wars().front().get_goals().size() == 1);
	// Once it reaches the border, the state can be claimed
	REQUIRE(world.get_province(1).set_owner(&two));
	world.order<add_war_goal_argument_t>(two.index, war, three.index, TAKE_STATE, world.get_province(5).index);
	CHECK(world.wars.get_wars().front().get_goals().size() == 2);
}
