#pragma once

#include <array>
#include <list>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

#include <openvic-dataloader/v2script/Parser.hpp>

#include "openvic-simulation/country/CountryInstance.hpp"
#include "openvic-simulation/dataloader/Dataloader.hpp"
#include "openvic-simulation/DefinitionManager.hpp"
#include "openvic-simulation/InstanceManager.hpp"
#include "openvic-simulation/economy/trading/MarketInstance.hpp"
#include "openvic-simulation/economy/trading/MarketSellOrder.hpp"
#include "openvic-simulation/history/Bookmark.hpp"
#include "openvic-simulation/map/ProvinceInstance.hpp"
#include "openvic-simulation/misc/GameRulesManager.hpp"

#include <snitch/snitch_macros_check.hpp>

namespace OpenVic::testing {
	using namespace std::literals;

	// The smallest world in which countries can exist and research, as the real game files can't be used in tests.
	struct World {
		static constexpr size_t COUNTRY_COUNT = 41; // including the rebels at index 0

		GameRulesManager game_rules_manager;
		GraphicalCultureType graphical_culture { "Generic", graphical_culture_index_t { 0 } };
		std::unique_ptr<DefinitionManager> definitions = std::make_unique<DefinitionManager>();
		std::unique_ptr<InstanceManager> instance;
		std::list<std::string> history_texts;
		std::list<ovdl::v2script::Parser> parsers; // Some managers keep nodes to parse later

		ovdl::v2script::ast::FileTree const* parse(std::string_view text) {
			ovdl::v2script::Parser& parser = parsers.emplace_back(ovdl::v2script::Parser::from_string(text));
			REQUIRE(parser.simple_parse());
			return parser.get_file_node();
		}

		static constexpr std::string_view PRODUCTION_TYPES =
			"iron_mine = { type = rgo mine = yes workforce = 1000 output_goods = iron value = 1 "
			"owner = { poptype = capitalists effect = output } "
			"employees = { { poptype = farmers effect = throughput amount = 1 } } } "
			"steel_artisan = { type = artisan workforce = 1000 input_goods = { iron = 10 } output_goods = steel value = 4 } "
			"steel_factory = { type = factory workforce = 1000 input_goods = { iron = 10 } output_goods = steel value = 5 "
			"owner = { poptype = capitalists effect = input effect_multiplier = -2.5 amount = 0.05 } "
			"employees = { { poptype = craftsmen effect = throughput amount = 0.8 } "
			"{ poptype = clerks effect = output effect_multiplier = 1.5 amount = 0.2 } } }";

		void load_definitions(const bool has_history) {
			// Reports the missing defines as errors, but sets the ones which can't be 0
			definitions->get_define_manager().load_defines_file(parse("defines = { pops = { PDEF_BASE_CON = 20 } }"));

			ModifierManager& modifiers = definitions->get_modifier_manager();
			REQUIRE(modifiers.setup_modifier_effects());

			GoodDefinitionManager& goods = definitions->get_economy_manager().get_good_definition_manager();
			REQUIRE(goods.load_goods_file(parse(
				"raw = { iron = { color = { 1 2 3 } cost = 1 available_from_start = yes } "
				"steel = { color = { 4 5 6 } cost = 5 available_from_start = yes } }"
			)));
			REQUIRE(goods.generate_modifiers(modifiers));

			IdeologyManager& ideologies = definitions->get_politics_manager().get_ideology_manager();
			REQUIRE(ideologies.load_ideology_file(parse(
				"group = { liberal = { color = { 1 2 3 } add_political_reform = { base = 1 } "
				"remove_political_reform = { base = 1 } add_social_reform = { base = 1 } remove_social_reform = { base = 1 } } }"
			)));

			PopManager& pops = definitions->get_pop_manager();
			REQUIRE(pops.setup_stratas());
			static constexpr std::array<std::pair<std::string_view, std::string_view>, 6> POP_TYPES {{
				{ "farmers", "sprite = 1 color = { 1 2 3 } strata = poor" },
				{ "craftsmen", "sprite = 2 color = { 1 2 4 } strata = poor unemployment = yes" },
				{ "clerks", "sprite = 3 color = { 1 2 5 } strata = middle unemployment = yes" },
				{ "capitalists", "sprite = 4 color = { 1 2 6 } strata = rich can_build = yes luxury_needs = { steel = 1000 }" },
				{ "aristocrats", "sprite = 5 color = { 1 2 7 } strata = rich" },
				{ "artisans", "sprite = 6 color = { 1 2 8 } strata = middle is_artisan = yes" }
			}};
			pops.reserve_pop_types_and_delayed_nodes(POP_TYPES.size());
			for (auto const& [identifier, text] : POP_TYPES) {
				REQUIRE(pops.load_pop_type_file(identifier, goods, ideologies, parse(text)));
			}
			pops.lock_pop_types();
			REQUIRE(pops.generate_modifiers(modifiers));

			definitions->get_military_manager().get_unit_type_manager().lock_all_unit_types();

			ovdl::v2script::Parser& production_type_parser = parsers.emplace_back(ovdl::v2script::Parser::from_string(
				PRODUCTION_TYPES
			));
			REQUIRE(production_type_parser.simple_parse());
			REQUIRE(definitions->get_economy_manager().get_production_type_manager().load_production_types_file(
				game_rules_manager, goods, pops, production_type_parser
			));
			REQUIRE(definitions->get_economy_manager().get_building_type_manager().load_buildings_file(
				goods, definitions->get_economy_manager().get_production_type_manager(), modifiers,
				parse(history_texts.emplace_back(fmt::format(
					"fort = {{ type = fort goods_cost = {{ iron = 1 }} time = 100 visibility = yes onmap = no max_level = 6 "
					"province = yes fort_level = 1 default_enabled = yes }} "
					"railroad = {{ type = infrastructure goods_cost = {{ iron = 1 }} time = 100 visibility = yes onmap = no max_level = 6 "
					"province = yes infrastructure = 0.16 default_enabled = yes {} }} "
					"naval_base = {{ type = naval_base goods_cost = {{ iron = 1 }} time = 100 visibility = yes onmap = no max_level = 6 "
					"province = yes port = yes naval_capacity = 1 default_enabled = yes }} "
					"steel_mill = {{ type = factory goods_cost = {{ iron = 100 }} time = 100 visibility = yes onmap = no max_level = 99 "
					"pop_build_factory = yes production_type = steel_factory default_enabled = yes }}",
					// Makes it depend on the rules of the ruling party, which only exists with history
					has_history ? "pop_build_factory = yes" : ""
				)))
			));
			REQUIRE(definitions->get_politics_manager().get_issue_manager().load_issues_file(
				modifiers, parse("party_issues = { economic_policy = { planned_economy = { rules = { build_factory = yes "
				"build_railway = yes expand_factory = yes open_factory = yes "
				"destroy_factory = yes can_subsidise = yes factory_priority = yes } } "
				"laissez_faire = { rules = { build_factory = no pop_build_factory = yes pop_expand_factory = yes } } } } "
				"political_reforms = { voting = { none = { } } }")
			));
			REQUIRE(definitions->get_politics_manager().get_government_type_manager().load_government_types_file(
				ideologies, parse("monarchy = { liberal = yes appoint_ruling_party = yes flagType = monarchy }")
			));
			REQUIRE(definitions->get_crime_manager().load_crime_modifiers(modifiers, parse("theft = { }")));
		}

		// With history every province also has a state, and countries get what these return
		struct history_t {
			std::string_view country;  // of every country, without the date
			std::string_view province; // of the province of the first country
			std::string_view pops;     // of the same province
		};

		World(
			std::optional<history_t> const& history = std::nullopt,
			std::string_view inventions_text = "gadget = { limit = { } chance = { base = 0 } }"
		) {
			load_definitions(history.has_value());

			TechnologyManager& technologies = definitions->get_research_manager().get_technology_manager();
			for (std::string_view folder : { "army_tech"sv, "culture_tech"sv, "industry_tech"sv }) {
				REQUIRE(technologies.add_technology_folder(folder));
			}
			technologies.lock_technology_folders();
			for (TechnologyFolder const& folder : technologies.get_technology_folders()) {
				REQUIRE(technologies.add_technology_area(memory::fmt::format("{}_area", folder), folder));
			}
			technologies.lock_technology_areas();
			REQUIRE(technologies.generate_modifiers(definitions->get_modifier_manager()));
			for (TechnologyArea const& area : technologies.get_technology_areas()) {
				for (int32_t level = 0; level < 3; ++level) {
					REQUIRE(technologies.add_technology(
						memory::fmt::format("{}_{}", area, level), const_cast<TechnologyArea*>(&area), 0, 1000, false, std::nullopt,
						{}, {}, {}, {}
					));
				}
			}
			technologies.lock_technologies();
			REQUIRE(technologies.generate_technology_lists());

			InventionManager& inventions = definitions->get_research_manager().get_invention_manager();
			REQUIRE(inventions.load_inventions_file(
				technologies, definitions->get_modifier_manager(),
				definitions->get_military_manager().get_unit_type_manager(),
				definitions->get_economy_manager().get_building_type_manager(), definitions->get_crime_manager(),
				parse(inventions_text)
			));
			inventions.lock_inventions();

			MapDefinition& map = definitions->get_map_definition();
			CountryDefinitionManager& countries = definitions->get_country_definition_manager();
			REQUIRE(map.set_max_provinces(province_index_t(COUNTRY_COUNT)));
			for (size_t index = 0; index < COUNTRY_COUNT; ++index) {
				REQUIRE(countries.add_country(
					memory::fmt::format("C{:02}", index), colour_t::from_integer(index), &graphical_culture,
					make_parties(), {}, false, {}
				));
				REQUIRE(map.add_province_definition(
					memory::fmt::format("{}", index + 1), colour_t::from_integer(index + 1)
				));
			}
			countries.lock_country_definitions();
			map.lock_province_definitions();
			if (history.has_value()) {
				load_history(*history);
			}

			REQUIRE(definitions->get_script_manager().get_condition_manager().setup_conditions(*definitions));
			REQUIRE(inventions.parse_scripts(*definitions));

			instance = std::make_unique<InstanceManager>(game_rules_manager, *definitions, []() -> void {});
			REQUIRE(instance->setup());
			if (history.has_value()) {
				instance->load_bookmark(bookmark);
				REQUIRE(instance->start_game_session());
				return;
			}

			for (CountryInstance& country : instance->get_country_instance_manager().get_country_instances()) {
				make_civilised(country);
				ProvinceInstance* province = instance->get_map_instance().get_province_instance_by_index(
					province_index_t(type_safe::get(country.index))
				);
				REQUIRE(province != nullptr);
				REQUIRE(province->set_owner(&country));
				REQUIRE(province->set_controller(&country));
			}
			REQUIRE(instance->start_game_session());
		}

		Bookmark bookmark { bookmark_index_t { 0 }, "start", "", Date {}, {} };

		IdentifierRegistry<CountryParty> make_parties() {
			IssueManager const& issues = definitions->get_politics_manager().get_issue_manager();
			IdentifierRegistry<CountryParty> parties { "parties" };
			for (std::string_view policy : { "planned_economy"sv, "laissez_faire"sv }) {
				memory::FixedVector<PartyPolicy const*, party_policy_group_index_t> policies {
					party_policy_group_index_t(1), issues.get_party_policy_by_identifier(policy)
				};
				REQUIRE(parties.emplace_item(
					policy, policy, Date {}, Date {}, &definitions->get_politics_manager().get_ideology_manager().get_ideologies().front(),
					std::move(policies)
				));
			}
			return parties;
		}

		void load_history(history_t const& history) {
			PopManager& pops = definitions->get_pop_manager();
			MapDefinition& map = definitions->get_map_definition();
			CountryDefinitionManager const& countries = definitions->get_country_definition_manager();
			REQUIRE(pops.get_culture_manager().load_graphical_culture_type_file(parse("Generic")));
			REQUIRE(pops.get_culture_manager().load_culture_file(countries, parse(
				"group = { leader = european is_overseas = no culture = { color = { 1 2 3 } first_names = { A } last_names = { B } } }"
			)));
			REQUIRE(pops.get_religion_manager().load_religion_file(parse("group = { faith = { icon = 1 color = { 1 2 3 } } }")));

			ProvinceHistoryManager& province_histories = definitions->get_history_manager().get_province_manager();
			CountryHistoryManager& country_histories = definitions->get_history_manager().get_country_manager();
			memory::vector<std::reference_wrapper<const ProvinceDefinition>> provinces;
			for (size_t index = 0; index < COUNTRY_COUNT; ++index) {
				ProvinceDefinition const& province = std::as_const(map).get_province_definitions()[index];
				provinces.push_back(province);
				REQUIRE(province_histories.load_province_history_file(*definitions, province, parse(history_texts.emplace_back(
					fmt::format("owner = C{:02} controller = C{:02} {}", index, index, index == 1 ? history.province : "")
				))));
				Dataloader dataloader;
				REQUIRE(country_histories.load_country_history_file(
					*definitions, dataloader, countries.get_country_definitions()[index],
					definitions->get_politics_manager().get_ideology_manager().get_ideologies(),
					definitions->get_politics_manager().get_government_type_manager().get_government_types(),
					parse(history.country)
				));
			}
			REQUIRE(province_histories.load_pop_history_file(*definitions, Date {}, parse(history_texts.emplace_back(
				fmt::format("2 = {{ {} }}", history.pops)
			)), nullptr));
			province_histories.lock_province_histories(map, false);
			REQUIRE(map.add_region("test_region", std::move(provinces), colour_t::from_integer(1)));
		}

		void make_civilised(CountryInstance& country) {
			CountryHistoryManager& histories = definitions->get_history_manager().get_country_manager();
			Dataloader dataloader;
			REQUIRE(histories.load_country_history_file(
				*definitions, dataloader, country.country_definition,
				definitions->get_politics_manager().get_ideology_manager().get_ideologies(),
				definitions->get_politics_manager().get_government_type_manager().get_government_types(),
				parse("civilized = yes")
			));
			for (auto const& [date, entry] : histories.get_country_history(country.country_definition)->get_entries()) {
				REQUIRE(country.apply_history_to_country(
					*entry, instance->get_country_instance_manager(), instance->get_global_flags(), instance->get_map_instance()
				));
			}
		}

		static size_t count_building_levels(CountryInstance const& country) {
			size_t levels = 0;
			for (ProvinceInstance const* province : country.get_owned_provinces()) {
				for (BuildingInstance const& building : province->get_buildings()) {
					levels += type_safe::get(building.get_level());
				}
			}
			return levels;
		}

		GoodDefinition const& get_iron() const {
			return definitions->get_economy_manager().get_good_definition_manager().get_good_definitions().front();
		}

		void give_cash(CountryInstance& country, const fixed_point_t money) {
			country.report_pop_income_tax(definitions->get_pop_manager().get_pop_types().front(), money, money);
		}

		// Ticks with iron for sale, as there are no pops to produce anything
		void tick_with_iron(const fixed_point_t quantity) {
			memory::vector<fixed_point_t> reusable_vector;
			instance->get_market_instance().place_market_sell_order(
				{
					get_iron().index, std::nullopt, quantity, nullptr,
					[](void*, SellResult const&, memory::vector<fixed_point_t>&) -> void {}
				},
				reusable_vector
			);
			instance->force_tick_and_update();
		}

		CountryInstance& get_country(const uint32_t index) {
			return instance->get_country_instance_manager().get_country_instance_by_index(country_index_t(index));
		}
	};
}
