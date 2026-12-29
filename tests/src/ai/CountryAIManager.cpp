#include <list>
#include <memory>
#include <string_view>

#include <openvic-dataloader/v2script/Parser.hpp>

#include "openvic-simulation/country/CountryInstance.hpp"
#include "openvic-simulation/dataloader/Dataloader.hpp"
#include "openvic-simulation/DefinitionManager.hpp"
#include "openvic-simulation/InstanceManager.hpp"
#include "openvic-simulation/misc/GameRulesManager.hpp"

#include <snitch/snitch_macros_check.hpp>
#include <snitch/snitch_macros_test_case.hpp>

using namespace OpenVic;
using namespace std::literals;

namespace {
	// The smallest world in which countries can exist and research, as the real game files can't be used in tests.
	struct World {
		static constexpr size_t COUNTRY_COUNT = 41; // including the rebels at index 0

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

		void load_definitions() {
			// Reports the missing defines as errors, but sets the one which can't be 0
			definitions->get_define_manager().load_defines_file(parse("defines = { }"));

			ModifierManager& modifiers = definitions->get_modifier_manager();
			REQUIRE(modifiers.setup_modifier_effects());

			GoodDefinitionManager& goods = definitions->get_economy_manager().get_good_definition_manager();
			REQUIRE(goods.load_goods_file(parse("raw = { iron = { color = { 1 2 3 } cost = 1 } }")));
			REQUIRE(goods.generate_modifiers(modifiers));

			IdeologyManager& ideologies = definitions->get_politics_manager().get_ideology_manager();
			REQUIRE(ideologies.load_ideology_file(parse(
				"group = { liberal = { color = { 1 2 3 } add_political_reform = { base = 1 } "
				"remove_political_reform = { base = 1 } add_social_reform = { base = 1 } remove_social_reform = { base = 1 } } }"
			)));

			PopManager& pops = definitions->get_pop_manager();
			REQUIRE(pops.setup_stratas());
			pops.reserve_pop_types_and_delayed_nodes(1);
			REQUIRE(pops.load_pop_type_file(
				"farmers", goods, ideologies, parse("sprite = 1 color = { 1 2 3 } strata = poor")
			));
			pops.lock_pop_types();
			REQUIRE(pops.generate_modifiers(modifiers));

			definitions->get_military_manager().get_unit_type_manager().lock_all_unit_types();

			REQUIRE(definitions->get_economy_manager().get_building_type_manager().load_buildings_file(
				goods, definitions->get_economy_manager().get_production_type_manager(), modifiers, parse(
					"fort = { type = fort goods_cost = { iron = 1 } time = 100 visibility = yes onmap = no max_level = 6 "
					"province = yes fort_level = 1 default_enabled = yes } "
					"railroad = { type = infrastructure goods_cost = { iron = 1 } time = 100 visibility = yes onmap = no max_level = 6 "
					"province = yes infrastructure = 0.16 default_enabled = yes } "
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
		}

		World() {
			load_definitions();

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
				parse("gadget = { limit = { } chance = { base = 0 } }")
			));
			inventions.lock_inventions();

			MapDefinition& map = definitions->get_map_definition();
			CountryDefinitionManager& countries = definitions->get_country_definition_manager();
			REQUIRE(map.set_max_provinces(province_index_t(COUNTRY_COUNT)));
			for (size_t index = 0; index < COUNTRY_COUNT; ++index) {
				REQUIRE(countries.add_country(
					memory::fmt::format("C{:02}", index), colour_t::from_integer(index), &graphical_culture,
					IdentifierRegistry<CountryParty> { "parties" }, {}, false, {}
				));
				REQUIRE(map.add_province_definition(
					memory::fmt::format("{}", index + 1), colour_t::from_integer(index + 1)
				));
			}
			countries.lock_country_definitions();
			map.lock_province_definitions();

			instance = std::make_unique<InstanceManager>(game_rules_manager, *definitions, []() -> void {});
			REQUIRE(instance->setup());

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

		CountryInstance& get_country(const uint32_t index) {
			return instance->get_country_instance_manager().get_country_instance_by_index(country_index_t(index));
		}
	};
}

TEST_CASE("AI runs every AI country and leaves the player alone", "[ai][ai-manager]") {
	World world;
	CountryInstance& rebels = world.get_country(0);
	CountryInstance& player = world.get_country(1);
	player.set_ai(false);
	const fixed_point_t player_education = player.get_education_spending_slider_value().get_value_untracked();

	world.instance->force_tick_and_update();

	size_t goal_count[AI_GOAL_COUNT] {};
	for (uint32_t index = 2; index < World::COUNTRY_COUNT; ++index) {
		CountryInstance& country = world.get_country(index);
		CHECK(country.get_current_research_untracked() != nullptr);
		CHECK(country.get_ai_state().next_goal_choice > world.instance->get_today());

		CountryAIState const& state = country.get_ai_state();
		CHECK(
			country.get_education_spending_slider_value().get_value_untracked()
			== calculate_ai_budget(state.goal, state.austerity, false).education
		);
		++goal_count[static_cast<size_t>(state.goal)];
	}
	size_t used_goals = 0;
	for (const size_t count : goal_count) {
		used_goals += count > 0;
	}
	CHECK(used_goals >= 4);

	// A year with every monthly update
	for (size_t day = 0; day < 365; ++day) {
		world.instance->force_tick_and_update();
	}

	size_t building_levels = 0;
	for (uint32_t index = 2; index < World::COUNTRY_COUNT; ++index) {
		building_levels += World::count_building_levels(world.get_country(index));
	}
	CHECK(building_levels > 0);

	for (CountryInstance* country : { &rebels, &player }) {
		CHECK(World::count_building_levels(*country) == 0);
		CHECK(country->get_current_research_untracked() == nullptr);
		CHECK(country->get_education_spending_slider_value().get_value_untracked() == player_education);
		CHECK(country->get_ai_state().next_goal_choice == Date {});
	}
}

TEST_CASE("A goal can be set from outside and is kept for a year", "[ai][ai-manager]") {
	World world;
	const country_index_t index { 5 };
	CountryInstance& country = world.get_country(5);
	world.instance->force_tick_and_update();

	const ai_goal_t goal = country.get_ai_state().goal == ai_goal_t::WELFARE ? ai_goal_t::MILITARY : ai_goal_t::WELFARE;
	REQUIRE(world.instance->queue_game_action<set_ai_goal_argument_t>(index, goal));
	for (size_t day = 0; day < 300; ++day) {
		world.instance->force_tick_and_update();
		REQUIRE(country.get_ai_state().goal == goal);
	}
	CHECK(
		country.get_education_spending_slider_value().get_value_untracked()
		== calculate_ai_budget(goal, country.get_ai_state().austerity, false).education
	);
}

TEST_CASE("Changing relations is limited and affects opinions", "[CountryRelation]") {
	using CRM = CountryRelationManager;
	using enum CRM::OpinionType;

	World world;
	CountryInstance& country = world.get_country(1);
	CountryInstance& target = world.get_country(2);
	const auto change_relation = [&](const int64_t change) -> void {
		CHECK(world.instance->queue_game_action<change_relation_argument_t>(country.index, target.index, change));
		world.instance->force_tick_and_update();
	};

	change_relation(-15);
	CHECK(country.get_relations_with(target) == -15);
	CHECK(target.get_relations_with(country) == -15);
	CHECK(country.get_opinion_of(target) == Neutral);

	change_relation(-35);
	CHECK(country.get_opinion_of(target) == Opposed);
	// Only the country which was insulted changes its mind
	CHECK(target.get_opinion_of(country) == Neutral);

	change_relation(-1000);
	CHECK(country.get_relations_with(target) == CRM::MIN_RELATION);
	CHECK(country.get_opinion_of(target) == Hostile);

	change_relation(1000);
	CHECK(country.get_relations_with(target) == CRM::MAX_RELATION);
	CHECK(country.get_opinion_of(target) == Neutral);

	country.set_opinion_of(target, Sphere);
	change_relation(-1000);
	CHECK(country.get_opinion_of(target) == Sphere);
	CHECK(target.get_sphere_owner_untracked() == &country);
}
