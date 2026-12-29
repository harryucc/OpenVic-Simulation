#include "openvic-simulation/military/Battle.hpp"

#include "WarWorld.hpp"

#include <snitch/snitch_macros_check.hpp>
#include <snitch/snitch_macros_misc.hpp>
#include <snitch/snitch_macros_test_case.hpp>

using namespace OpenVic;
using namespace OpenVic::testing;

using enum battle_result_t;

namespace {
	struct BattleWorld : WarWorld {
		BattleManager const& battles = instance->get_battle_manager();
		WarManager& wars = instance->get_war_manager();

		void declare_war(uint32_t country, uint32_t target) {
			order<declare_war_argument_t>(
				get_country(country).index, get_country(target).index,
				war_demand_t::HUMILIATE, get_province(1).index
			);
			REQUIRE(get_country(country).is_at_war_with(get_country(target)));
		}
		// Returns after how many days all battles were over
		uint32_t finish_battles(uint32_t max_days = 300) {
			uint32_t days = 0;
			while (!battles.get_battles().empty() && days < max_days) {
				pass_days(1);
				++days;
			}
			REQUIRE(battles.get_battles().empty());
			return days;
		}
		BattleReport const& get_report() {
			REQUIRE_FALSE(battles.get_reports().empty());
			return battles.get_reports().back();
		}
		static fixed_point_t get_strength(ArmyInstance const& army) {
			fixed_point_t strength = 0;
			for (RegimentInstance const& regiment : army.get_regiment_instances()) {
				strength += regiment.get_strength();
			}
			return strength;
		}
	};
}

TEST_CASE("Armies at war fight when they meet, others don't", "[battle]") {
	BattleWorld world;
	ArmyInstance& defender = world.add_army(1, 3, { "infantry", "infantry" });
	ArmyInstance& attacker = world.add_army(2, 4, { "infantry", "infantry" });
	world.pass_days(2);
	world.declare_war(1, 2);
	world.pass_days(2);
	CHECK(world.battles.get_battles().empty());

	world.move(attacker, 3);
	world.pass_days(5);
	REQUIRE(world.battles.get_battles().size() == 1);
	Battle const& battle = world.battles.get_battles().front();
	CHECK(&battle.get_province() == &world.get_province(3));
	CHECK(battle.get_attacker().get_country() == &world.get_country(2));
	CHECK(battle.get_defender().get_country() == &world.get_country(1));
	CHECK(battle.get_attacker().get_initial_strength() == 6);
	CHECK(defender.is_in_combat());
	CHECK(attacker.is_in_combat());
	CHECK(world.battles.get_battle_in(world.get_province(3)) == &battle);
	CHECK(world.battles.get_battle_in(world.get_province(4)) == nullptr);
	CHECK(world.get_province(3).get_controller() == &world.get_country(1));
}

TEST_CASE("The bigger army wins, the smaller one retreats", "[battle]") {
	BattleWorld world;
	ArmyInstance& winner = world.add_army(1, 3, { "infantry", "infantry", "infantry", "infantry" });
	ArmyInstance& loser = world.add_army(2, 4, { "infantry", "infantry" });
	const unique_id_t loser_id = loser.unique_id;
	const fixed_point_t prestige = world.get_country(1).get_prestige_untracked();
	world.declare_war(1, 2);
	world.move(loser, 3);
	world.pass_days(5);
	REQUIRE(world.battles.get_battles().size() == 1);

	const uint32_t days = world.finish_battles();
	CHECK(days > 5);
	CHECK(days < 90);
	BattleReport const& report = world.get_report();
	CHECK(report.result == DEFENDER_WON);
	REQUIRE(report.attackers.size() == 1);
	CHECK(report.attackers.front() == &world.get_country(2));
	CHECK(report.attacker_losses > report.defender_losses);
	CHECK(report.attacker_losses < report.attacker_strength);
	CHECK(world.get_country(1).get_prestige_untracked() > prestige);
	CHECK(world.wars.get_wars().front().get_battle_score() > 0);
	CHECK(world.wars.get_wars().front().get_score() > 0);

	// On the way home it can't get orders
	REQUIRE(world.instance->get_unit_instance_manager().get_unit_instance_group_by_unique_id(loser_id) == &loser);
	CHECK(loser.is_retreating());
	CHECK_FALSE(loser.is_in_combat());
	CHECK_FALSE(winner.is_in_combat());
	world.move(loser, 2);
	world.pass_days(8);
	CHECK(world.get_place(loser) == 4);
	CHECK_FALSE(loser.is_retreating());
	CHECK(world.battles.get_battles().empty());
}

TEST_CASE("An army without a way out surrenders", "[battle]") {
	BattleWorld world;
	ArmyInstance& winner = world.add_army(1, 3, { "infantry", "infantry", "infantry", "infantry" });
	world.add_army(2, 4, { "infantry", "infantry" });
	world.declare_war(1, 2);
	world.move(winner, 4);
	world.pass_days(5);
	REQUIRE(world.battles.get_battles().size() == 1);
	// All the land around belongs to the enemy
	world.finish_battles();
	CHECK(world.get_report().result == ATTACKER_WON);
	CHECK(world.get_report().defender_losses == 6);
	CHECK(world.get_country(2).get_armies().empty());
	CHECK(world.get_province(4).get_armies().size() == 1);
}

TEST_CASE("A tiny army is overrun", "[battle]") {
	BattleWorld world;
	world.add_army(1, 3, {
		"infantry", "infantry", "infantry", "infantry", "infantry", "infantry",
		"infantry", "infantry", "infantry", "infantry", "infantry"
	});
	ArmyInstance& tiny = world.add_army(2, 4, { "infantry" });
	world.declare_war(1, 2);
	world.move(tiny, 3);
	world.pass_days(6);
	CHECK(world.battles.get_battles().empty());
	CHECK(world.get_report().result == DEFENDER_WON);
	CHECK(world.get_report().defender_losses == 0);
	CHECK(world.get_country(2).get_armies().empty());
}

TEST_CASE("Armies can be ordered to leave a battle after some days", "[battle]") {
	BattleWorld world;
	world.add_army(1, 3, { "infantry", "infantry" });
	ArmyInstance& attacker = world.add_army(2, 4, { "infantry", "infantry" });
	world.declare_war(1, 2);
	world.move(attacker, 3);
	while (world.battles.get_battles().empty()) {
		world.pass_days(1);
	}
	world.move(attacker, 4);
	CHECK(attacker.is_in_combat());
	CHECK_FALSE(attacker.is_moving());
	world.order<split_unit_group_argument_t>(attacker.get_country().index, attacker.unique_id);
	CHECK(world.get_country(2).get_armies().size() == 1);

	world.pass_days(BattleManager::MIN_DAYS_BEFORE_RETREAT);
	world.move(attacker, 4);
	CHECK(attacker.is_retreating());
	CHECK_FALSE(attacker.is_in_combat());
	world.pass_days(1);
	CHECK(world.battles.get_battles().empty());
	CHECK(world.get_report().result == DEFENDER_WON);
	world.pass_days(5);
	CHECK(world.get_place(attacker) == 4);
}

TEST_CASE("Reinforcements join a battle", "[battle]") {
	BattleWorld world;
	world.add_army(1, 3, { "infantry", "infantry" });
	ArmyInstance& reserve = world.add_army(1, 2, { "infantry", "infantry", "infantry" });
	ArmyInstance& attacker = world.add_army(2, 4, { "infantry", "infantry" });
	world.declare_war(1, 2);
	world.move(attacker, 3);
	world.pass_days(6);
	REQUIRE(world.battles.get_battles().size() == 1);
	CHECK(world.battles.get_battles().front().get_defender().get_armies().size() == 1);
	world.move(reserve, 3);
	world.pass_days(5);
	REQUIRE(world.battles.get_battles().size() == 1);
	CHECK(world.battles.get_battles().front().get_defender().get_armies().size() == 2);
	CHECK(world.battles.get_battles().front().get_defender().get_initial_strength() == 15);
	CHECK(reserve.is_in_combat());
	world.finish_battles();
	CHECK(world.get_report().result == DEFENDER_WON);
}

TEST_CASE("Peace ends a battle without a winner", "[battle]") {
	BattleWorld world;
	ArmyInstance& defender = world.add_army(1, 3, { "infantry", "infantry" });
	ArmyInstance& attacker = world.add_army(2, 4, { "infantry", "infantry" });
	world.declare_war(1, 2);
	world.move(attacker, 3);
	world.pass_days(6);
	REQUIRE(world.battles.get_battles().size() == 1);
	const unique_id_t war = world.wars.get_wars().front().get_id();
	const country_index_t one = world.get_country(1).index;
	const country_index_t two = world.get_country(2).index;
	world.order<offer_peace_argument_t>(one, war, two, peace_terms_t::WHITE_PEACE);
	world.order<answer_peace_offer_argument_t>(two, war, one, true);
	REQUIRE(world.wars.get_wars().empty());
	world.pass_days(1);
	CHECK(world.battles.get_battles().empty());
	CHECK(world.get_report().result == NO_WINNER);
	CHECK_FALSE(defender.is_in_combat());
	CHECK_FALSE(attacker.is_in_combat());
}

TEST_CASE("Losses are taken from the soldiers and filled up again", "[battle]") {
	BattleWorld world;
	world.add_soldiers(3, "native", 12000);
	world.pass_days(1);
	ArmyInstance& army = world.add_army(1, 3, { "infantry" });
	RegimentInstance& regiment = army.get_regiment_instances().front();
	REQUIRE(regiment.get_pop() != nullptr);
	UnitInstanceManager& units = world.instance->get_unit_instance_manager();

	CHECK(units.kill_soldiers(regiment, 1) == 1);
	CHECK(regiment.get_strength() == 2);
	// A third of a regiment of 3000, half of them die
	CHECK(regiment.get_pop()->get_size() == 11500);
	CHECK(units.kill_soldiers(regiment, 5) == 2);
	CHECK(regiment.get_strength() == 0);
	CHECK(regiment.get_pop()->get_size() == 10500);

	world.pass_days(62);
	CHECK(regiment.get_strength() > 0);
	CHECK(regiment.get_strength() < 1);
	world.pass_days(400);
	CHECK(regiment.get_strength() == 3);
}

TEST_CASE("Organization comes back while an army rests", "[battle]") {
	BattleWorld world;
	ArmyInstance& army = world.add_army(1, 3, { "infantry" });
	RegimentInstance& regiment = army.get_regiment_instances().front();
	world.pass_days(40);
	const fixed_point_t max_organisation = regiment.get_max_organisation();
	REQUIRE(max_organisation > 0);
	regiment.change_organisation(-1000);
	CHECK(regiment.get_organisation() == 0);
	world.pass_days(10);
	const fixed_point_t rested = regiment.get_organisation();
	CHECK(rested > 0);
	CHECK(rested < max_organisation);
	world.pass_days(200);
	CHECK(regiment.get_organisation() > rested);
	CHECK(regiment.get_organisation() <= max_organisation);
}

TEST_CASE("Battles between even armies end", "[battle]") {
	for (size_t round = 0; round < 6; ++round) {
		BattleWorld world;
		ArmyInstance* defender = nullptr;
		ArmyInstance* attacker = nullptr;
		if (round % 2 == 0) {
			defender = &world.add_army(1, 3, { "infantry", "cavalry", "infantry", "cavalry", "infantry" });
			attacker = &world.add_army(2, 4, { "infantry", "infantry", "infantry", "cavalry", "cavalry" });
		} else {
			defender = &world.add_army(1, 3, { "infantry" });
			attacker = &world.add_army(2, 4, { "cavalry" });
		}
		// Different days of the month, so also with reinforcements in between
		world.pass_days(static_cast<uint32_t>(round * 5));
		world.declare_war(1, 2);
		world.move(*attacker, 3);
		world.pass_days(6);
		CHECK(world.finish_battles() < 120);
		BattleReport const& report = world.get_report();
		CHECK(report.result != NO_WINNER);
		CHECK(report.attacker_losses > 0);
		CHECK(report.defender_losses > 0);
		CHECK(report.attacker_losses <= report.attacker_strength);
		CHECK(report.defender_losses <= report.defender_strength);
	}
}
