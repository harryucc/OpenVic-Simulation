#pragma once

#include <cstdint>
#include <functional>

#include "openvic-simulation/core/memory/Vector.hpp"
#include "openvic-simulation/core/object/Date.hpp"
#include "openvic-simulation/core/object/FixedPoint.hpp"
#include "openvic-simulation/core/random/RandomGenerator.hpp"
#include "openvic-simulation/types/UnitBranchType.hpp"
#include "openvic-simulation/types/UniqueId.hpp"
#include "openvic-simulation/utility/Getters.hpp"

namespace OpenVic {
	struct CountryInstance;
	struct InstanceManager;
	struct LeaderInstance;
	struct MilitaryDefines;
	struct ModifierEffectCache;
	struct ProvinceInstance;

	enum struct battle_result_t : uint8_t { ATTACKER_WON, DEFENDER_WON, NO_WINNER };

	// Armies of allies on one side of a battle
	struct BattleSide {
		friend struct BattleManager;

		// Where each regiment stands, 0 for an empty place
		using line_t = memory::vector<unique_id_t>;

	private:
		// The country of the first army, which gets the prestige and stays set after all armies left
		CountryInstance* PROPERTY_PTR(country, nullptr);
		// Everyone who took part, also those who left
		memory::vector<CountryInstance const*> SPAN_PROPERTY(countries);
		memory::vector<unique_id_t> SPAN_PROPERTY(armies);
		line_t SPAN_PROPERTY(front);
		line_t SPAN_PROPERTY(back);
		int32_t PROPERTY(dice, 0);
		// Everything that is added to the dice, for the last fight
		int32_t PROPERTY(bonus, 0);
		// Both in thousands of men
		fixed_point_t PROPERTY(initial_strength);
		fixed_point_t PROPERTY(losses);
	};

	// Fought on land, see BattleManager for the rules
	struct Battle {
		friend struct BattleManager;

	private:
		// The report has the same one
		unique_id_t PROPERTY(id);
		BattleSide PROPERTY(attacker);
		BattleSide PROPERTY(defender);
		int32_t PROPERTY(days, 0);
		int32_t PROPERTY(width, 0);
		std::reference_wrapper<ProvinceInstance> PROPERTY(province);
		Date PROPERTY(start_date);

	public:
		Battle(unique_id_t new_id, ProvinceInstance& new_province, Date new_start_date)
			: id { new_id }, province { new_province }, start_date { new_start_date } {}
	};

	// A battle which is over
	struct BattleReport {
		unique_id_t id;
		ProvinceInstance const* province;
		// The first country of each side started the battle
		memory::vector<CountryInstance const*> attackers;
		memory::vector<CountryInstance const*> defenders;
		Date start_date;
		Date end_date;
		battle_result_t result;
		// In thousands of men
		fixed_point_t attacker_strength;
		fixed_point_t defender_strength;
		fixed_point_t attacker_losses;
		fixed_point_t defender_losses;
	};

	// Armies at war fight when they meet in a province. Both sides form a front, behind which artillery supports. They roll
	// dice every few days and damage each other's organisation and strength every day, until all regiments of one side are
	// out of organisation and it retreats. The rules follow Project Alice's description of the original,
	// https://github.com/schombert/Project-Alice/blob/main/docs/rules.md, with the simplifications noted in the source.
	struct BattleManager {
		// Orders to leave a battle are ignored before this many days
		static constexpr int32_t MIN_DAYS_BEFORE_RETREAT = 5;
		static constexpr size_t MAX_REPORTS = 50;

	private:
		InstanceManager& instance_manager;
		MilitaryDefines const& military_defines;
		ModifierEffectCache const& modifier_effect_cache;
		RandomU32 random_number_generator;

		memory::vector<Battle> SPAN_PROPERTY(battles);
		// The newest is last
		memory::vector<BattleReport> SPAN_PROPERTY(reports);

		unique_id_t last_battle_id = 0;

		void start_battles();
		void join(BattleSide& side, ArmyInstance& army);
		// Adds armies which arrived and removes those which left
		void update_armies(Battle& battle);
		void update_lines(Battle& battle, BattleSide& side, size_t opposing_regiments);
		int32_t get_bonus(Battle const& battle, bool is_attacker) const;
		void fight(Battle& battle);
		void end(Battle& battle, battle_result_t result, bool is_loser_destroyed);
		// Returns whether the battle is over
		bool tick_battle(Battle& battle);

	public:
		BattleManager(
			InstanceManager& new_instance_manager, MilitaryDefines const& new_military_defines,
			ModifierEffectCache const& new_modifier_effect_cache
		);

		Battle const* get_battle_in(ProvinceInstance const& province) const;
		// nullptr if nobody leads this side
		LeaderInstance const* find_leader(BattleSide const& side, bool is_attacker) const;
		void tick();
	};
}
