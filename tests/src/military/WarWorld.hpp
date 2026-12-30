#pragma once

#include <list>
#include <memory>
#include <string_view>

#include <openvic-dataloader/v2script/Parser.hpp>

#include "openvic-simulation/country/CountryInstance.hpp"
#include "openvic-simulation/DefinitionManager.hpp"
#include "openvic-simulation/InstanceManager.hpp"
#include "openvic-simulation/economy/production/ArtisanalProducerDeps.hpp"
#include "openvic-simulation/population/PopDeps.hpp"
#include "openvic-simulation/military/Deployment.hpp"
#include "openvic-simulation/misc/GameRulesManager.hpp"
#include "openvic-simulation/population/PopsAggregateDeps.hpp"

#include <snitch/snitch_macros_check.hpp>

namespace OpenVic::testing {
	// A small map with armies, as the real game files can't be used in tests. Every step costs 100, times 3 for the hills
	// of province 5. Infantry covers 24 a day, cavalry 48, ships 48.
	//
	//   1 - 2 - 3 - 4     Countries: 1 owns 1, 2 and 3; 2 owns 4; 3 owns 5 and 6. 2 and 3 also touch at an impassable
	//   |       |         border between 1 and 6.
	//   5 ----- 6
	//
	//   7 - 8 are sea, 7 touches 1 and 8 touches 4. Every province is a state, except that 2 and 3 are one together.
	struct WarWorld {
		GameRulesManager game_rules_manager;
		GraphicalCultureType graphical_culture { "Generic", graphical_culture_index_t { 0 } };
		std::unique_ptr<DefinitionManager> definitions = std::make_unique<DefinitionManager>();
		std::unique_ptr<InstanceManager> instance;
		std::list<ovdl::v2script::Parser> parsers; // Some managers keep nodes to parse later

		ovdl::v2script::ast::FileTree const* parse(std::string_view text) {
			ovdl::v2script::Parser& parser = parsers.emplace_back(ovdl::v2script::Parser::from_string(text));
			REQUIRE(parser.simple_parse());
			return parser.get_file_node();
		}

		ProvinceDefinition& get_province_definition(std::string_view identifier) {
			ProvinceDefinition const* province =
				std::as_const(definitions->get_map_definition()).get_province_definition_by_identifier(identifier);
			REQUIRE(province != nullptr);
			return const_cast<ProvinceDefinition&>(*province);
		}

		void load_definitions() {
			// Reports the missing defines as errors, but loads those which are there
			definitions->get_define_manager().load_defines_file(parse(
				"defines = { pops = { PDEF_BASE_CON = 20 } military = { LAND_SPEED_MODIFIER = 0.25 NAVAL_SPEED_MODIFIER = 0.25 "
				"POP_MIN_SIZE_FOR_REGIMENT_NONCORE_MULTIPLIER = 1 POP_MIN_SIZE_FOR_REGIMENT = 1000 "
				"POP_SIZE_PER_REGIMENT = 3000 BASE_COMBAT_WIDTH = 30 BASE_MILITARY_TACTICS = 1 DIG_IN_INCREASE_EACH_DAYS = 10 "
				"LEADER_RECRUIT_COST = 10 LEADER_MAX_RANDOM_PRESTIGE = 0.1 REINFORCE_SPEED = 0.2 SOLDIER_TO_POP_DAMAGE = 0.5 RECON_UNIT_RATIO = 0.1 "
				"SIEGE_BRIGADES_MIN = 1 SIEGE_BRIGADES_MAX = 5 SIEGE_BRIGADES_BONUS = 0.5 } "
				"diplomacy = { MAX_WARSCORE_FROM_BATTLES = 50 PEACE_COST_PRESTIGE = 10 PEACE_COST_DEMAND_STATE = 20 "
				"PEACE_COST_ANNEX = 90 "
				"INFAMY_DEMAND_STATE = 5 INFAMY_ANNEX = 10 BREAKTRUCE_INFAMY_DEMAND_STATE = 3 BREAKTRUCE_PRESTIGE_ANNEX = -7 "
				"DECLAREWAR_RELATION_ON_ACCEPT = -50 BASE_TRUCE_MONTHS = 60 PRESTIGE_REDUCTION_BASE = 5 "
				"PRESTIGE_PRESTIGE_BASE = 4 ALLIANCE_DIPLOMATIC_COST = 1 INCREASERELATION_DIPLOMATIC_COST = 1 "
				"INCREASERELATION_RELATION_ON_ACCEPT = 25 CB_GENERATION_BASE_SPEED = 1 MAX_INFLUENCE = 100 } }"
			));

			ModifierManager& modifiers = definitions->get_modifier_manager();
			REQUIRE(modifiers.setup_modifier_effects());

			GoodDefinitionManager& goods = definitions->get_economy_manager().get_good_definition_manager();
			REQUIRE(goods.load_goods_file(parse("raw = { iron = { color = { 1 2 3 } cost = 1 available_from_start = yes } }")));
			REQUIRE(goods.generate_modifiers(modifiers));

			IdeologyManager& ideologies = definitions->get_politics_manager().get_ideology_manager();
			REQUIRE(ideologies.load_ideology_file(parse(
				"group = { liberal = { color = { 1 2 3 } add_political_reform = { base = 1 } "
				"remove_political_reform = { base = 1 } add_social_reform = { base = 1 } remove_social_reform = { base = 1 } } }"
			)));

			PopManager& pops = definitions->get_pop_manager();
			REQUIRE(pops.setup_stratas());
			pops.reserve_pop_types_and_delayed_nodes(2);
			REQUIRE(pops.load_pop_type_file(
				"farmers", goods, ideologies, parse("sprite = 1 color = { 1 2 3 } strata = poor")
			));
			REQUIRE(pops.load_pop_type_file(
				"soldiers", goods, ideologies, parse("sprite = 2 color = { 1 2 3 } strata = poor can_be_recruited = yes")
			));
			pops.lock_pop_types();
			REQUIRE(pops.generate_modifiers(modifiers));

			TerrainTypeManager& terrains = definitions->get_map_definition().get_terrain_type_manager();
			REQUIRE(terrains.add_terrain_type("hills", colour_t::from_integer(1), {}, 3, 0, 0, false));
			terrains.lock_terrain_types();
			REQUIRE(terrains.generate_modifiers(modifiers));

			UnitTypeManager& units = definitions->get_military_manager().get_unit_type_manager();
			const auto add_unit_type = [&units, &goods](
				std::string_view name, UnitType::unit_category_t category, fixed_point_t speed, bool is_ship
			) -> void {
				UnitType::unit_type_args_t args;
				args.icon = 1;
				args.unit_category = category;
				args.max_strength = 3;
				args.default_organisation = 30;
				args.maximum_speed = speed;
				args.build_time = Timespan(30);
				args.starts_unlocked = name != "cavalry";
				args.build_cost.emplace(&goods.get_good_definitions().front(), 30);
				ShipType::ship_type_args_t ship_args;
				ship_args.naval_icon = 1;
				RegimentType::regiment_type_args_t regiment_args;
				if (name == "ironclad") {
					ship_args.min_port_level = 2;
					ship_args.limit_per_port = 1;
				} else if (name == "guard") {
					regiment_args.allowed_cultures = regiment_allowed_cultures_t::PRIMARY_CULTURE;
				}
				REQUIRE((is_ship ? units.add_ship_type(name, args, ship_args) : units.add_regiment_type(name, args, regiment_args)));
			};
			units.reserve_all_unit_types(5);
			add_unit_type("infantry", UnitType::unit_category_t::INFANTRY, 4, false);
			add_unit_type("cavalry", UnitType::unit_category_t::CAVALRY, 8, false);
			add_unit_type("guard", UnitType::unit_category_t::INFANTRY, 4, false);
			add_unit_type("frigate", UnitType::unit_category_t::LIGHT_SHIP, 8, true);
			add_unit_type("ironclad", UnitType::unit_category_t::BIG_SHIP, 8, true);
			units.lock_all_unit_types();
			REQUIRE(units.generate_modifiers(modifiers));

			REQUIRE(definitions->get_economy_manager().get_building_type_manager().load_buildings_file(
				goods, definitions->get_economy_manager().get_production_type_manager(), modifiers, parse(
					"fort = { type = fort goods_cost = { iron = 1 } time = 100 visibility = yes onmap = no max_level = 6 "
					"province = yes fort_level = 1 default_enabled = yes } "
					"railroad = { type = infrastructure goods_cost = { iron = 1 } time = 100 visibility = yes onmap = no max_level = 6 "
					"province = yes infrastructure = 0.25 default_enabled = yes } "
					"naval_base = { type = naval_base goods_cost = { iron = 1 } time = 100 visibility = yes onmap = no max_level = 6 "
					"province = yes port = yes naval_capacity = 1 default_enabled = yes }"
				)
			));
			REQUIRE(definitions->get_politics_manager().get_issue_manager().load_issues_file(
				modifiers, parse("party_issues = { } political_reforms = { voting = { none = { } } }")
			));
			REQUIRE(definitions->get_politics_manager().get_government_type_manager().load_government_types_file(
				ideologies, parse("monarchy = { liberal = yes appoint_ruling_party = yes flagType = monarchy }")
			));
			REQUIRE(definitions->get_crime_manager().load_crime_modifiers(modifiers, parse("theft = { }")));

			TechnologyManager& technologies = definitions->get_research_manager().get_technology_manager();
			REQUIRE(technologies.load_technology_file_folders_and_areas(parse(
				"folders = { army_tech = { doctrine } } schools = { }"
			)));
			REQUIRE(technologies.generate_modifiers(modifiers));
			REQUIRE(technologies.load_technologies_file(
				modifiers, units, definitions->get_economy_manager().get_building_type_manager(),
				parse("drill = { area = doctrine year = 1836 cost = 1 ai_chance = { factor = 1 } }")
			));
			technologies.lock_technologies();
			InventionManager& inventions = definitions->get_research_manager().get_invention_manager();
			REQUIRE(inventions.add_invention(
				"march", {}, false, {}, {}, {}, false, false,
				ConditionScript { scope_type_t::COUNTRY, scope_type_t::COUNTRY, scope_type_t::NO_SCOPE },
				ConditionalWeightBase { scope_type_t::COUNTRY, scope_type_t::COUNTRY, scope_type_t::NO_SCOPE }, {}
			));
			inventions.lock_inventions();
		}

		void load_map() {
			MapDefinition& map = definitions->get_map_definition();
			REQUIRE(map.set_max_provinces(province_index_t(8)));
			for (uint32_t number = 1; number <= 8; ++number) {
				REQUIRE(map.add_province_definition(memory::fmt::format("{}", number), colour_t::from_integer(number)));
				REQUIRE(map.get_path_map_land().try_add_point(number, {}));
			}
			map.lock_province_definitions();
			REQUIRE(map.set_water_province_list({ "7", "8" }));
			map.lock_water_provinces();
			for (auto const& [name, provinces] : std::initializer_list<
				std::pair<std::string_view, memory::vector<std::string_view>>
			> { { "west", { "1" } }, { "middle", { "2", "3" } }, { "east", { "4" } }, { "south", { "5" } }, { "hills", { "6" } } }) {
				memory::vector<std::reference_wrapper<const ProvinceDefinition>> definitions_in_region;
				for (std::string_view province : provinces) {
					definitions_in_region.emplace_back(get_province_definition(province));
				}
				REQUIRE(map.add_region(name, std::move(definitions_in_region), colour_t::from_integer(1)));
			}
			map.lock_regions();
			REQUIRE(map.load_province_positions(
				definitions->get_economy_manager().get_building_type_manager(), parse(
					"1 = { unit = { x = 0 y = 100 } } 2 = { unit = { x = 100 y = 100 } } 3 = { unit = { x = 200 y = 100 } } "
					"4 = { unit = { x = 300 y = 100 } } 5 = { unit = { x = 0 y = 200 } } 6 = { unit = { x = 200 y = 200 } } "
					"7 = { unit = { x = 0 y = 0 } } 8 = { unit = { x = 100 y = 0 } }"
				)
			));
			for (auto const& [from, to] : std::initializer_list<std::pair<std::string_view, std::string_view>> {
				{ "1", "2" }, { "2", "3" }, { "3", "4" }, { "1", "5" }, { "5", "6" }, { "3", "6" }, { "1", "6" },
				{ "1", "7" }, { "7", "8" }, { "4", "8" }
			}) {
				REQUIRE(map.add_standard_adjacency(get_province_definition(from), get_province_definition(to)));
			}
			REQUIRE(map.add_special_adjacency(
				get_province_definition("1"), get_province_definition("6"),
				ProvinceDefinition::adjacency_t::type_t::IMPASSABLE, nullptr, 0
			));
		}

		// Country 1 has the first one as its primary culture
		void load_cultures() {
			CultureManager& cultures = definitions->get_pop_manager().get_culture_manager();
			REQUIRE(cultures.add_graphical_culture_type("Generic"));
			cultures.lock_graphical_culture_types();
			REQUIRE(cultures.add_culture_group(
				"group", "european", &cultures.get_graphical_culture_types().front(), false, nullptr
			));
			cultures.lock_culture_groups();
			for (std::string_view name : { "native", "foreign" }) {
				REQUIRE(cultures.add_culture(
					name, colour_t::from_integer(1), cultures.get_culture_groups().front(), {}, {}, 0, nullptr
				));
			}
			cultures.lock_cultures();

			ReligionManager& religions = definitions->get_pop_manager().get_religion_manager();
			REQUIRE(religions.add_religion_group("group"));
			religions.lock_religion_groups();
			REQUIRE(religions.add_religion("faith", colour_t::from_integer(1), religions.get_religion_groups().front(), 1, false));
			religions.lock_religions();
		}

		WarWorld() {
			load_definitions();
			load_map();

			CountryDefinitionManager& countries = definitions->get_country_definition_manager();
			for (std::string_view name : { "REB", "ONE", "TWO", "THR" }) {
				REQUIRE(countries.add_country(
					name, colour_t::from_integer(1), &graphical_culture,
					IdentifierRegistry<CountryParty> { "parties" }, {}, false, {}
				));
			}
			countries.lock_country_definitions();
			load_cultures();

			instance = std::make_unique<InstanceManager>(game_rules_manager, *definitions, []() -> void {});
			REQUIRE(instance->setup());
			for (CountryInstance& country : instance->get_country_instance_manager().get_country_instances()) {
				country.set_ai(false);
			}
			for (auto const& [number, owner] : std::initializer_list<std::pair<uint32_t, uint32_t>> {
				{ 1, 1 }, { 2, 1 }, { 3, 1 }, { 4, 2 }, { 5, 3 }, { 6, 3 }
			}) {
				REQUIRE(get_province(number).set_owner(&get_country(owner)));
				REQUIRE(get_province(number).set_controller(&get_country(owner)));
			}
			PopManager const& pops = definitions->get_pop_manager();
			const PopsAggregateDeps pops_aggregate_deps = get_pops_aggregate_deps();
	REQUIRE(instance->get_map_instance().get_state_manager().generate_states(
				definitions->get_map_definition(), instance->get_map_instance(), pops_aggregate_deps,
				pops.get_stratas(), pops.get_pop_types()
			));
			REQUIRE(instance->start_game_session());
		}

		PopsAggregateDeps get_pops_aggregate_deps() const {
			PopManager const& pops = definitions->get_pop_manager();
			return {
				ideology_index_t(definitions->get_politics_manager().get_ideology_manager().get_ideology_count()),
				party_policy_index_t(definitions->get_politics_manager().get_issue_manager().get_party_policy_count()),
				pop_type_index_t(pops.get_pop_type_count()),
				reform_index_t(definitions->get_politics_manager().get_issue_manager().get_reform_count()),
				strata_index_t(pops.get_strata_count())
			};
				}

		CountryInstance& get_country(uint32_t index) {
			return instance->get_country_instance_manager().get_country_instance_by_index(country_index_t(index));
		}
		ProvinceInstance& get_province(uint32_t number) {
			ProvinceInstance* province = instance->get_map_instance().get_province_instance_from_number(number);
			REQUIRE(province != nullptr);
			return *province;
		}
		RegimentType const& get_regiment_type(std::string_view name) {
			RegimentType const* type =
				definitions->get_military_manager().get_unit_type_manager().get_regiment_type_by_identifier(name);
			REQUIRE(type != nullptr);
			return *type;
		}

		ArmyInstance& add_army(uint32_t country, uint32_t province, std::initializer_list<std::string_view> types) {
			ProvinceDefinition const& location = get_province(province).province_definition;
			memory::vector<RegimentDeployment> regiments;
			for (std::string_view type : types) {
				regiments.emplace_back("Regiment", get_regiment_type(type), &location);
			}
			memory::vector<ArmyDeployment> armies;
			armies.emplace_back("Army", location, std::move(regiments), std::nullopt);
			const Deployment deployment { "test", std::move(armies), {}, {} };
			REQUIRE(instance->get_unit_instance_manager().generate_deployment(
				instance->get_map_instance(), get_country(country), deployment
			));
			return get_country(country).get_armies().back();
		}
		NavyInstance& add_navy(uint32_t country, uint32_t province) {
			memory::vector<ShipDeployment> ships;
			ships.emplace_back("Ship", *definitions->get_military_manager().get_unit_type_manager().get_ship_type_by_identifier("frigate"));
			memory::vector<NavyDeployment> navies;
			navies.emplace_back("Navy", get_province(province).province_definition, std::move(ships), std::nullopt);
			const Deployment deployment { "test", {}, std::move(navies), {} };
			REQUIRE(instance->get_unit_instance_manager().generate_deployment(
				instance->get_map_instance(), get_country(country), deployment
			));
			return get_country(country).get_navies().back();
		}

		void add_soldiers(uint32_t province, std::string_view culture, int32_t size) {
			struct NewPop : PopBase {
				NewPop(PopType const& type, Culture const& culture, Religion const& religion, pop_size_t size)
					: PopBase { type, culture, religion, size, 0, 0, nullptr } {}
			};
			PopManager const& pops = definitions->get_pop_manager();
			const NewPop pop {
				*pops.get_pop_type_by_identifier("soldiers"), *pops.get_culture_manager().get_culture_by_identifier(culture),
				pops.get_religion_manager().get_religions().front(), pop_size_t(size)
			};
			const ArtisanalProducerDeps artisanal_producer_deps {
				definitions->get_define_manager().get_economy_defines(),
				definitions->get_economy_manager().get_good_definition_manager().get_good_definitions(),
				definitions->get_modifier_manager().get_modifier_effect_cache()
			};
			const PopsAggregateDeps pops_aggregate_deps = get_pops_aggregate_deps();
			REQUIRE(get_province(province).add_pop_vec(
				std::span<const PopBase> { static_cast<PopBase const*>(&pop), 1 },
				{ artisanal_producer_deps, instance->get_market_instance(), pops_aggregate_deps }
			));
		}

		template<typename Action, typename... Args>
		void order(Args&&... args) {
			REQUIRE(instance->queue_game_action<Action>(std::forward<Args>(args)...));
			REQUIRE(instance->update_clock());
			instance->await_background_tick();
		}
		void move(UnitInstanceGroup const& group, uint32_t province, bool append = false) {
			order<move_unit_group_argument_t>(
				group.get_country().index, group.unique_id, get_province(province).index, append
			);
		}
		void pass_days(uint32_t days) {
			for (uint32_t day = 0; day < days; ++day) {
				instance->force_tick_and_update();
			}
		}
		static uint32_t get_place(UnitInstanceGroup const& group) {
			return group.get_location().province_definition.get_province_number();
		}
	};
}
