#include "Battle.hpp"

#include <algorithm>
#include <array>
#include <limits>
#include <utility>

#include "openvic-simulation/country/CountryInstance.hpp"
#include "openvic-simulation/defines/MilitaryDefines.hpp"
#include "openvic-simulation/economy/BuildingInstance.hpp"
#include "openvic-simulation/economy/BuildingType.hpp"
#include "openvic-simulation/InstanceManager.hpp"
#include "openvic-simulation/map/ProvinceInstance.hpp"
#include "openvic-simulation/map/TerrainType.hpp"
#include "openvic-simulation/military/LeaderTrait.hpp"
#include "openvic-simulation/military/UnitInstanceGroup.hpp"
#include "openvic-simulation/modifier/ModifierEffectCache.hpp"
#include "openvic-simulation/population/Pop.hpp"

using namespace OpenVic;

// Regiments below either of these can't fight any more
static constexpr fixed_point_t MIN_ORGANISATION = fixed_point_t::_1;
static constexpr fixed_point_t MIN_STRENGTH = fixed_point_t::_0_10;
static constexpr int32_t DAYS_PER_ROLL = 5;
static constexpr int32_t MIN_WIDTH = 2;
static constexpr int32_t MAX_WIDTH = 30;
// A side with less than 1 / this of the other's men is destroyed when the battle starts
static constexpr int32_t OVERRUN_FACTOR = 10;
// The description uses the same number for damage to organisation and strength, but they are on different scales (30 and 3).
// With this estimate even sides fight for about a month and lose about a third of their men.
static constexpr int32_t ORGANISATION_DAMAGE_PER_STRENGTH_DAMAGE = 30;

static constexpr std::array<fixed_point_t, 19> DAMAGE_TABLE {
	fixed_point_t::_0, fixed_point_t(2) / 100, fixed_point_t(4) / 100, fixed_point_t(6) / 100, fixed_point_t(8) / 100,
	fixed_point_t(10) / 100, fixed_point_t(12) / 100, fixed_point_t(16) / 100, fixed_point_t(20) / 100,
	fixed_point_t(25) / 100, fixed_point_t(30) / 100, fixed_point_t(35) / 100, fixed_point_t(40) / 100,
	fixed_point_t(45) / 100, fixed_point_t(50) / 100, fixed_point_t(60) / 100, fixed_point_t(70) / 100,
	fixed_point_t(80) / 100, fixed_point_t(90) / 100
};

static fixed_point_t get_damage_factor(const int32_t roll) {
	// The table starts at -1, and 2 is always added to the roll
	return DAMAGE_TABLE[std::clamp<int32_t>(roll + 3, 0, DAMAGE_TABLE.size() - 1)];
}

namespace {
	struct regiment_stats_t {
		fixed_point_t attack;
		fixed_point_t defence;
		fixed_point_t discipline;
		fixed_point_t support;
		fixed_point_t maneuver;
	};
}

static regiment_stats_t get_stats(
	ModifierEffectCache const& modifier_effect_cache, CountryInstance const& country, RegimentType const& type
) {
	ModifierEffectCache::regiment_type_effects_t const& base_effects = modifier_effect_cache.get_army_base_effects();
	ModifierEffectCache::regiment_type_effects_t const& type_effects =
		modifier_effect_cache.get_regiment_type_effects()[type.index];
	const auto get_bonus = [&country](ModifierEffect const* base_effect, ModifierEffect const* type_effect) -> fixed_point_t {
		return country.get_modifier_effect_value(*base_effect) + country.get_modifier_effect_value(*type_effect);
	};

	regiment_stats_t stats {
		.attack = type.attack + get_bonus(base_effects.get_attack(), type_effects.get_attack()),
		.defence = type.defence + get_bonus(base_effects.get_defence(), type_effects.get_defence()),
		.discipline = type.discipline + get_bonus(base_effects.get_discipline(), type_effects.get_discipline()),
		.support = type.support + get_bonus(base_effects.get_support(), type_effects.get_support()),
		.maneuver = type.maneuver + get_bonus(base_effects.get_maneuver(), type_effects.get_maneuver())
	};
	if (stats.discipline <= 0) {
		stats.discipline = 1;
	}
	return stats;
}

static bool can_fight(RegimentInstance const& regiment) {
	return regiment.get_organisation() >= MIN_ORGANISATION && regiment.get_strength() >= MIN_STRENGTH;
}

static bool can_join(ArmyInstance const& army) {
	return !army.empty() && !army.is_exiled() && !army.is_retreating() && army.get_transport_navy() == nullptr;
}

static int32_t get_fort_level(ProvinceInstance const& province) {
	int32_t fort_level = 0;
	for (BuildingInstance const& building : province.get_buildings()) {
		fort_level += static_cast<int32_t>(
			type_safe::get(building.get_level()) * type_safe::get(building.building_type.fort_level)
		);
	}
	return fort_level;
}

static ArmyInstance* find_army(UnitInstanceManager& units, const unique_id_t id) {
	UnitInstanceGroup* const group = units.get_unit_instance_group_by_unique_id(id);
	return group != nullptr && group->branch == unit_branch_t::LAND ? static_cast<ArmyInstance*>(group) : nullptr;
}

template<typename Function>
static void for_each_army(UnitInstanceManager& units, BattleSide const& side, Function&& function) {
	for (const unique_id_t id : side.get_armies()) {
		if (ArmyInstance* const army = find_army(units, id); army != nullptr) {
			function(*army);
		}
	}
}

template<typename Function>
static void for_each_regiment(UnitInstanceManager& units, BattleSide const& side, Function&& function) {
	for_each_army(units, side, [&function](ArmyInstance& army) -> void {
		for (RegimentInstance& regiment : army.get_regiment_instances()) {
			function(army, regiment);
		}
	});
}

static fixed_point_t get_strength(UnitInstanceManager& units, BattleSide const& side) {
	fixed_point_t strength = 0;
	for_each_regiment(units, side, [&strength](ArmyInstance const&, RegimentInstance const& regiment) -> void {
		strength += regiment.get_strength();
	});
	return strength;
}

static size_t count_able_regiments(UnitInstanceManager& units, BattleSide const& side) {
	size_t count = 0;
	for_each_regiment(units, side, [&count](ArmyInstance const&, RegimentInstance const& regiment) -> void {
		count += can_fight(regiment);
	});
	return count;
}

static bool is_enemy_of_side(UnitInstanceManager& units, CountryInstance const& country, BattleSide const& side) {
	bool is_enemy = false;
	for_each_army(units, side, [&country, &is_enemy](ArmyInstance const& army) -> void {
		is_enemy |= country.is_at_war_with(army.get_country());
	});
	return is_enemy;
}

BattleManager::BattleManager(
	InstanceManager& new_instance_manager, MilitaryDefines const& new_military_defines,
	ModifierEffectCache const& new_modifier_effect_cache
) : instance_manager { new_instance_manager },
	military_defines { new_military_defines },
	modifier_effect_cache { new_modifier_effect_cache },
	// Always the same, so games can be repeated
	random_number_generator { 1836 } {}

Battle const* BattleManager::get_battle_in(ProvinceInstance const& province) const {
	const auto it = std::find_if(battles.begin(), battles.end(), [&province](Battle const& battle) -> bool {
		return &battle.get_province() == &province;
	});
	return it != battles.end() ? &*it : nullptr;
}

void BattleManager::join(BattleSide& side, ArmyInstance& army) {
	if (side.armies.empty() && side.country == nullptr) {
		side.country = &instance_manager.get_country_instance_manager().get_country_instance_by_index(
			army.get_country().index
		);
	}
	side.armies.push_back(army.unique_id);
	if (std::find(side.countries.begin(), side.countries.end(), &army.get_country()) == side.countries.end()) {
		side.countries.push_back(&army.get_country());
	}
	for (RegimentInstance const& regiment : army.get_regiment_instances()) {
		side.initial_strength += regiment.get_strength();
	}
	instance_manager.get_unit_instance_manager().enter_combat(army, instance_manager.get_today());
}

void BattleManager::start_battles() {
	// Whoever was there first defends. Armies which came on the same day defend if their side holds the province.
	const auto is_defender = [](ArmyInstance const& army, ArmyInstance const& other) -> bool {
		if (army.get_arrival_date() != other.get_arrival_date()) {
			return army.get_arrival_date() < other.get_arrival_date();
		}
		CountryInstance const* const controller = army.get_location().get_controller();
		if (controller != nullptr) {
			const bool holds = !army.get_country().is_at_war_with(*controller);
			if (holds != !other.get_country().is_at_war_with(*controller)) {
				return holds;
			}
		}
		return army.unique_id < other.unique_id;
	};

	for (CountryInstance& country : instance_manager.get_country_instance_manager().get_country_instances()) {
		if (!country.is_at_war()) {
			continue;
		}
		for (ArmyInstance& army : country.get_armies()) {
			ProvinceInstance* const province = instance_manager.get_map_instance().get_province_instance_by_index(
				army.get_location().index
			);
			if (!can_join(army) || army.is_in_combat() || get_battle_in(*province) != nullptr) {
				continue;
			}
			for (ArmyInstance& other : province->get_armies()) {
				if (can_join(other) && country.is_at_war_with(other.get_country())) {
					Battle& battle = battles.emplace_back(++last_battle_id, *province, instance_manager.get_today());
					const bool defends = is_defender(army, other);
					join(battle.defender, defends ? army : other);
					join(battle.attacker, defends ? other : army);
					break;
				}
			}
		}
	}
}

void BattleManager::update_armies(Battle& battle) {
	UnitInstanceManager& units = instance_manager.get_unit_instance_manager();

	const auto remove_absent = [&units, &battle](BattleSide& side, BattleSide const& enemies) -> void {
		std::erase_if(side.armies, [&](const unique_id_t id) -> bool {
			ArmyInstance* const army = find_army(units, id);
			if (army == nullptr) {
				return true;
			}
			if (
				can_join(*army) && &army->get_location() == &battle.get_province()
				&& (enemies.armies.empty() || is_enemy_of_side(units, army->get_country(), enemies))
			) {
				return false;
			}
			units.leave_combat(*army);
			return true;
		});
	};
	remove_absent(battle.attacker, battle.defender);
	remove_absent(battle.defender, battle.attacker);
	if (battle.attacker.armies.empty() || battle.defender.armies.empty()) {
		return;
	}

	for (ArmyInstance& army : battle.get_province().get_armies()) {
		if (!can_join(army) || army.is_in_combat()) {
			continue;
		}
		const bool fights_attacker = is_enemy_of_side(units, army.get_country(), battle.attacker);
		const bool fights_defender = is_enemy_of_side(units, army.get_country(), battle.defender);
		// Enemies of both sides wait for the winner
		if (fights_attacker != fights_defender) {
			join(fights_defender ? battle.attacker : battle.defender, army);
		}
	}
}

static fixed_point_t get_leader_value(LeaderInstance const& leader, ModifierEffect const& effect) {
	fixed_point_t value = 0;
	for (LeaderTrait const* const trait : { leader.get_personality(), leader.get_background() }) {
		if (trait != nullptr) {
			value += trait->get_effect(effect);
		}
	}
	return value;
}

// The leader with the best trait for this side leads everyone. The original weighs all traits here.
LeaderInstance const* BattleManager::find_leader(BattleSide const& side, const bool is_attacker) const {
	ModifierEffect const& effect =
		is_attacker ? *modifier_effect_cache.get_attack_leader() : *modifier_effect_cache.get_defence_leader();
	LeaderInstance const* best = nullptr;
	for_each_army(instance_manager.get_unit_instance_manager(), side, [&](ArmyInstance const& army) -> void {
		LeaderInstance const* const leader = army.get_leader();
		if (leader != nullptr && (best == nullptr || get_leader_value(*leader, effect) > get_leader_value(*best, effect))) {
			best = leader;
		}
	});
	return best;
}

void BattleManager::update_lines(Battle& battle, BattleSide& side, const size_t opposing_regiments) {
	struct candidate_t {
		unique_id_t id;
		fixed_point_t value;
		bool is_support;
	};
	memory::vector<candidate_t> candidates;
	for_each_regiment(
		instance_manager.get_unit_instance_manager(), side,
		[&](ArmyInstance const& army, RegimentInstance const& regiment) -> void {
			if (can_fight(regiment)) {
				const regiment_stats_t stats =
					get_stats(modifier_effect_cache, army.get_country(), regiment.get_regiment_type());
				candidates.push_back({
					regiment.unique_id,
					(stats.attack + stats.defence + stats.maneuver) * regiment.get_organisation() * regiment.get_strength(),
					stats.support > 0
				});
			}
		}
	);
	std::sort(candidates.begin(), candidates.end(), [](candidate_t const& left, candidate_t const& right) -> bool {
		return left.value != right.value ? left.value > right.value : left.id < right.id;
	});

	// Regiments stay where they are for as long as they can fight
	const auto keep_able = [&candidates, &battle](BattleSide::line_t& line) -> void {
		line.resize(battle.width, 0);
		for (unique_id_t& id : line) {
			const auto it = std::find_if(candidates.begin(), candidates.end(), [id](candidate_t const& candidate) -> bool {
				return candidate.id == id;
			});
			if (it == candidates.end()) {
				id = 0;
			} else {
				candidates.erase(it);
			}
		}
	};
	keep_able(side.front);
	keep_able(side.back);

	const auto take = [&candidates](const bool is_support) -> unique_id_t {
		const auto it = std::find_if(candidates.begin(), candidates.end(), [is_support](candidate_t const& candidate) -> bool {
			return candidate.is_support == is_support;
		});
		if (it == candidates.end()) {
			return 0;
		}
		const unique_id_t id = it->id;
		candidates.erase(it);
		return id;
	};

	// The front fills from the centre, and only as far as there is someone to fight
	const size_t places = std::min<size_t>(battle.width, std::max<size_t>(opposing_regiments, 1));
	const size_t centre = side.front.size() / 2;
	const auto get_place = [centre, &side](const size_t order) -> size_t {
		const size_t offset = (order + 1) / 2;
		return (order % 2 == 0 ? centre + offset : centre - offset) % side.front.size();
	};
	for (size_t order = 0; order < side.front.size(); ++order) {
		const size_t place = get_place(order);
		unique_id_t& front = side.front[place];
		unique_id_t& back = side.back[place];
		if (front == 0 && order < places) {
			front = take(false);
			if (front == 0) {
				front = std::exchange(back, 0);
			}
			if (front == 0) {
				front = take(true);
			}
			// Without reserves the line closes its gaps from the outside, so that the last regiments still meet
			for (size_t outer = side.front.size() - 1; front == 0 && outer > order; --outer) {
				front = std::exchange(side.front[get_place(outer)], 0);
			}
		}
		if (front != 0 && back == 0) {
			back = take(true);
		}
	}
}

int32_t BattleManager::get_bonus(Battle const& battle, const bool is_attacker) const {
	UnitInstanceManager& units = instance_manager.get_unit_instance_manager();
	BattleSide const& side = is_attacker ? battle.attacker : battle.defender;
	BattleSide const& enemies = is_attacker ? battle.defender : battle.attacker;

	fixed_point_t bonus = 0;
	if (LeaderInstance const* const leader = find_leader(side, is_attacker); leader != nullptr) {
		bonus += get_leader_value(
			*leader, is_attacker ? *modifier_effect_cache.get_attack_leader() : *modifier_effect_cache.get_defence_leader()
		);
	}
	if (side.country->is_gas_attack_unlocked() && !enemies.country->is_gas_defence_unlocked()) {
		bonus += static_cast<int32_t>(military_defines.get_gas_attack_modifier());
	}

	if (!is_attacker) {
		if (battle.get_province().get_terrain_type() != nullptr) {
			bonus += battle.get_province().get_terrain_type()->get_defence_bonus();
		}
		// The worst dug in army counts, and scouts of the attacker make digging in less useful
		int32_t dig_in_level = std::numeric_limits<int32_t>::max();
		for_each_army(units, side, [&dig_in_level](ArmyInstance const& army) -> void {
			dig_in_level = std::min<int32_t>(dig_in_level, army.get_dig_in_level());
		});
		fixed_point_t scouts = 0;
		for_each_regiment(units, enemies, [&scouts](ArmyInstance const&, RegimentInstance const& regiment) -> void {
			if (regiment.get_regiment_type().reconnaissance > 0) {
				scouts += regiment.get_strength();
			}
		});
		const fixed_point_t needed_scouts = get_strength(units, enemies) * military_defines.get_recon_unit_ratio();
		const fixed_point_t scouting =
			needed_scouts > 0 ? std::min(scouts / needed_scouts, fixed_point_t::_1) : fixed_point_t::_0;
		bonus += fixed_point_t { dig_in_level } / (1 + scouting);
	}
	return bonus.round<int32_t>();
}

void BattleManager::fight(Battle& battle) {
	UnitInstanceManager& units = instance_manager.get_unit_instance_manager();

	if (battle.days % DAYS_PER_ROLL == 0) {
		battle.attacker.dice = static_cast<int32_t>(random_number_generator() % 10);
		battle.defender.dice = static_cast<int32_t>(random_number_generator() % 10);
		if (battle.days > 0 && battle.attacker.dice > battle.defender.dice) {
			for_each_army(units, battle.defender, [](ArmyInstance& army) -> void {
				army.lose_dig_in_level();
			});
		}
	}

	// The country with the narrowest front sets the width
	int32_t width = MAX_WIDTH;
	for (BattleSide const* const side : { &battle.attacker, &battle.defender }) {
		for_each_army(units, *side, [&width](ArmyInstance const& army) -> void {
			width = std::min<int32_t>(width, type_safe::get(army.get_country().get_combat_width()));
		});
	}
	if (battle.get_province().get_terrain_type() != nullptr) {
		width = (
			(1 + battle.get_province().get_terrain_type()->get_combat_width_percentage_change()) * width
		).round<int32_t>();
	}
	battle.width = std::clamp(width, MIN_WIDTH, MAX_WIDTH);

	const size_t attackers = count_able_regiments(units, battle.attacker);
	const size_t defenders = count_able_regiments(units, battle.defender);
	update_lines(battle, battle.attacker, defenders);
	update_lines(battle, battle.defender, attackers);
	battle.attacker.bonus = get_bonus(battle, true);
	battle.defender.bonus = get_bonus(battle, false);

	struct damage_t {
		BattleSide& side;
		RegimentInstance& regiment;
		fixed_point_t organisation;
		fixed_point_t strength;
	};
	memory::vector<damage_t> damages;

	const auto find_country = [&units](BattleSide const& side, const unique_id_t regiment_id) -> CountryInstance const* {
		CountryInstance const* country = nullptr;
		for_each_regiment(units, side, [&country, regiment_id](ArmyInstance const& army, RegimentInstance const& regiment) -> void {
			if (regiment.unique_id == regiment_id) {
				country = &army.get_country();
			}
		});
		return country;
	};

	const auto attack = [&](BattleSide const& side, BattleSide& enemies, const bool is_attacker) -> void {
		const fixed_point_t factor = get_damage_factor(side.dice + side.bonus) * 2;
		// Forts protect defenders from attackers who are at war with whoever holds the province
		const bool is_protected = is_attacker && battle.get_province().get_controller() != nullptr
			&& side.country->is_at_war_with(*battle.get_province().get_controller());
		const fixed_point_t protection =
			1 + (is_protected ? fixed_point_t { get_fort_level(battle.get_province()) } / 10 : fixed_point_t::_0);

		for (BattleSide::line_t const* const line : { &side.front, &side.back }) {
			for (int32_t place = 0; place < static_cast<int32_t>(line->size()); ++place) {
				const unique_id_t id = (*line)[place];
				if (id == 0) {
					continue;
				}
				RegimentInstance const& regiment = static_cast<RegimentInstance&>(*units.get_unit_instance_by_unique_id(id));
				const regiment_stats_t stats =
					get_stats(modifier_effect_cache, *find_country(side, id), regiment.get_regiment_type());

				// The closest enemy in reach
				const int32_t reach = std::max(stats.maneuver.floor<int32_t>(), 0);
				unique_id_t target_id = 0;
				for (int32_t distance = 0; distance <= reach && target_id == 0; ++distance) {
					for (const int32_t target_place : { place - distance, place + distance }) {
						if (
							target_id == 0 && target_place >= 0 && target_place < static_cast<int32_t>(enemies.front.size())
						) {
							target_id = enemies.front[target_place];
						}
					}
				}
				if (target_id == 0) {
					continue;
				}
				RegimentInstance& target = static_cast<RegimentInstance&>(*units.get_unit_instance_by_unique_id(target_id));
				CountryInstance const& target_country = *find_country(enemies, target_id);
				const regiment_stats_t target_stats =
					get_stats(modifier_effect_cache, target_country, target.get_regiment_type());

				fixed_point_t damage = regiment.get_strength() * factor
					* (std::max((is_attacker ? stats.attack : stats.defence), fixed_point_t::_0) / 10 + 1) / protection;
				if (line == &side.back) {
					damage *= stats.support;
				}
				const fixed_point_t tactics = target_country.get_military_tactics();
				damages.push_back({
					enemies, target, damage / target_stats.discipline,
					damage / (tactics > 0 ? tactics : fixed_point_t::_1) / ORGANISATION_DAMAGE_PER_STRENGTH_DAMAGE
				});
			}
		}
	};
	attack(battle.attacker, battle.defender, true);
	attack(battle.defender, battle.attacker, false);

	// Both sides hit at the same time
	for (damage_t const& damage : damages) {
		damage.regiment.change_organisation(-damage.organisation);
		damage.side.losses += units.kill_soldiers(damage.regiment, damage.strength);
	}
	++battle.days;
}

void BattleManager::end(Battle& battle, const battle_result_t result, const bool is_loser_destroyed) {
	using enum battle_result_t;

	UnitInstanceManager& units = instance_manager.get_unit_instance_manager();

	if (result != NO_WINNER) {
		BattleSide& winner = result == ATTACKER_WON ? battle.attacker : battle.defender;
		BattleSide& loser = result == ATTACKER_WON ? battle.defender : battle.attacker;
		if (is_loser_destroyed) {
			loser.losses += get_strength(units, loser);
		}

		// Whoever lost the larger part of their men gives prestige to the other. Skirmishes hardly matter.
		const auto get_relative_losses = [](BattleSide const& side) -> fixed_point_t {
			return side.initial_strength > 0 ? side.losses / side.initial_strength : fixed_point_t::_0;
		};
		const fixed_point_t total_relative_losses = get_relative_losses(winner) + get_relative_losses(loser);
		if (total_relative_losses > 0) {
			const fixed_point_t prestige = get_relative_losses(loser) / total_relative_losses
				* std::min(loser.losses / 10, fixed_point_t::_1) * (1 + military_defines.get_leader_prestige_land_gain());
			winner.country->change_prestige(
				prestige * (1 + winner.country->get_modifier_effect_value(*modifier_effect_cache.get_prestige_gain_multiplier()))
			);
			loser.country->change_prestige(-prestige);
		}
		instance_manager.get_war_manager().add_battle_score(
			*winner.country, *loser.country,
			std::max((loser.losses - winner.losses) / 5, fixed_point_t::_0) + fixed_point_t::_0_10
		);

		for (const unique_id_t id : loser.armies) {
			ArmyInstance* const army = find_army(units, id);
			if (army == nullptr) {
				continue;
			}
			units.leave_combat(*army);
			if (is_loser_destroyed) {
				units.disband_group(*army);
			} else if (units.remove_weak_units(*army, MIN_STRENGTH)) {
				// Without a way out the army surrenders
				if (!units.retreat(instance_manager.get_map_instance(), *army, instance_manager.get_today())) {
					for (RegimentInstance const& regiment : army->get_regiment_instances()) {
						loser.losses += regiment.get_strength();
					}
					units.disband_group(*army);
				}
			}
		}
	}

	for (BattleSide const* const side : { &battle.attacker, &battle.defender }) {
		for (const unique_id_t id : side->armies) {
			ArmyInstance* const army = find_army(units, id);
			if (army != nullptr && !army->is_retreating()) {
				units.leave_combat(*army);
				units.remove_weak_units(*army, MIN_STRENGTH);
			}
		}
	}

	if (reports.size() >= MAX_REPORTS) {
		reports.erase(reports.begin());
	}
	reports.push_back({
		battle.id, &battle.get_province(), battle.attacker.countries, battle.defender.countries, battle.start_date,
		instance_manager.get_today(), result, battle.attacker.initial_strength, battle.defender.initial_strength, battle.attacker.losses, battle.defender.losses
	});
}

bool BattleManager::tick_battle(Battle& battle) {
	using enum battle_result_t;

	UnitInstanceManager& units = instance_manager.get_unit_instance_manager();

	update_armies(battle);
	if (battle.attacker.armies.empty() || battle.defender.armies.empty()) {
		// They left, or their countries made peace
		const bool is_still_war = battle.attacker.country->is_at_war_with(*battle.defender.country);
		end(
			battle,
			!is_still_war || (battle.attacker.armies.empty() && battle.defender.armies.empty()) ? NO_WINNER
				: battle.attacker.armies.empty() ? DEFENDER_WON : ATTACKER_WON,
			false
		);
		return true;
	}

	const auto find_loser = [&](const bool is_first_day) -> bool {
		const fixed_point_t attackers = get_strength(units, battle.attacker);
		const fixed_point_t defenders = get_strength(units, battle.defender);
		const bool attacker_broken = count_able_regiments(units, battle.attacker) == 0
			|| (is_first_day && attackers * OVERRUN_FACTOR < defenders);
		const bool defender_broken = count_able_regiments(units, battle.defender) == 0
			|| (is_first_day && defenders * OVERRUN_FACTOR < attackers);
		if (!attacker_broken && !defender_broken) {
			return false;
		}
		// If both break at once the defenders hold the field. Whoever can't fight at all on the first day is overrun.
		end(battle, attacker_broken ? DEFENDER_WON : ATTACKER_WON, is_first_day && attacker_broken != defender_broken);
		return true;
	};
	if (battle.days == 0 && find_loser(true)) {
		return true;
	}
	fight(battle);
	return find_loser(false);
}

void BattleManager::tick() {
	start_battles();
	std::erase_if(battles, [this](Battle& battle) -> bool {
		return tick_battle(battle);
	});
}
