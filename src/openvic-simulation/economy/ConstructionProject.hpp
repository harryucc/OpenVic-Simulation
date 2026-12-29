#pragma once

#include "openvic-simulation/core/object/FixedPoint.hpp"
#include "openvic-simulation/types/fixed_point/FixedPointMap.hpp"
#include "openvic-simulation/utility/Getters.hpp"

namespace OpenVic {
	struct CountryInstance;
	struct GoodDefinition;

	// The goods a country has to gather before something can be built. While a project is gathering, the country that pays
	// buys the goods through its national stockpile, see CountryInstance::calculate_government_good_needs.
	struct ConstructionProject {
		// How long gathering takes at full construction spending if the market has everything
		static constexpr int32_t DAYS_TO_GATHER = 30;

	private:
		CountryInstance* PROPERTY_PTR(payer, nullptr);
		fixed_point_map_t<GoodDefinition const*> PROPERTY(goods_needed);
		fixed_point_map_t<GoodDefinition const*> PROPERTY(goods_gathered);

	public:
		void start(CountryInstance& new_payer, fixed_point_map_t<GoodDefinition const*>&& new_goods_needed);
		// Goods which were already gathered are lost
		void stop();

		fixed_point_t get_missing_quantity(GoodDefinition const& good) const;
		// How much of the good should be gathered in one day, never more than what is missing
		fixed_point_t get_daily_quantity(GoodDefinition const& good, fixed_point_t spending_slider) const;
		void gather(GoodDefinition const& good, fixed_point_t quantity);

		bool is_everything_gathered() const;
		// The average over all goods, in the range [0, 1]
		fixed_point_t get_gathered_proportion() const;
	};
}
