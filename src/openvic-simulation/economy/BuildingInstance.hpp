#pragma once

#include "openvic-simulation/core/object/Date.hpp"
#include "openvic-simulation/core/object/FixedPoint.hpp"
#include "openvic-simulation/economy/BuildingLevel.hpp"
#include "openvic-simulation/economy/ConstructionProject.hpp"
#include "openvic-simulation/economy/ProjectSponsor.hpp"
#include "openvic-simulation/types/HasIdentifier.hpp"

namespace OpenVic {
	struct BuildingType;
	struct CountryInstance;
	struct ModifierEffectCache;
	struct ProvinceInstance;

	struct BuildingInstance : HasIdentifier { // used in the actual game
		// Preparing is gathering the goods, the build time only starts counting with Expanding
		enum class ExpansionState { CannotExpand, CanExpand, Preparing, Expanding };

	private:
		building_level_t PROPERTY(level);
		ExpansionState PROPERTY(expansion_state, ExpansionState::CannotExpand);
		Date PROPERTY(start_date);
		Date PROPERTY(end_date);
		fixed_point_t PROPERTY(expansion_progress);
		ConstructionProject PROPERTY(construction_project);
		// Of the current expansion, or the last one if there is none
		project_sponsor_t PROPERTY(sponsor, project_sponsor_t::GOVERNMENT);

		bool _can_expand() const;

	public:
		BuildingType const& building_type;

		BuildingInstance(BuildingType const& new_building_type, building_level_t new_level = building_level_t { 0 });
		BuildingInstance(BuildingInstance&&) = default;

		constexpr bool is_expansion_in_progress() const {
			return expansion_state == ExpansionState::Preparing || expansion_state == ExpansionState::Expanding;
		}

		bool expand(
			ModifierEffectCache const& modifier_effect_cache,
			CountryInstance& actor,
			ProvinceInstance const& location,
			project_sponsor_t new_sponsor = project_sponsor_t::GOVERNMENT
		);
		// Pays and starts gathering, without checking if the building is allowed. Fails if there isn't enough cash.
		bool start_expansion(CountryInstance& actor, project_sponsor_t new_sponsor = project_sponsor_t::GOVERNMENT);
		// The goods and money spent on it are lost
		void cancel_expansion();
		// Also makes the country which pays for it forget the project, so the building can be destroyed straight away
		void cancel_expansion(CountryInstance& payer);
		void update_gamestate(Date today);
		void tick(Date today);
		void set_level(const building_level_t new_level);
	};
}
