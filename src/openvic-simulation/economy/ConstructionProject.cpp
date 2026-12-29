#include "ConstructionProject.hpp"

#include <algorithm>
#include <utility>

using namespace OpenVic;

// The market can round the last bit of a scarce good down to nothing, so don't wait for it forever
static constexpr fixed_point_t NEGLIGIBLE_QUANTITY = fixed_point_t::_0_01 / 2;

void ConstructionProject::start(CountryInstance& new_payer, fixed_point_map_t<GoodDefinition const*>&& new_goods_needed) {
	payer = &new_payer;
	goods_needed = std::move(new_goods_needed);
	goods_gathered.clear();
}

void ConstructionProject::stop() {
	payer = nullptr;
	goods_needed.clear();
	goods_gathered.clear();
}

fixed_point_t ConstructionProject::get_missing_quantity(GoodDefinition const& good) const {
	const auto needed = goods_needed.find(&good);
	if (needed == goods_needed.end()) {
		return 0;
	}
	const auto gathered = goods_gathered.find(&good);
	const fixed_point_t missing = gathered == goods_gathered.end() ? needed->second : needed->second - gathered->second;
	return missing > NEGLIGIBLE_QUANTITY ? missing : fixed_point_t::_0;
}

fixed_point_t ConstructionProject::get_daily_quantity(GoodDefinition const& good, const fixed_point_t spending_slider) const {
	const fixed_point_t missing = get_missing_quantity(good);
	if (missing <= 0) {
		return 0;
	}
	return std::min(
		std::max(goods_needed.find(&good)->second / DAYS_TO_GATHER, NEGLIGIBLE_QUANTITY) * spending_slider,
		missing
	);
}

void ConstructionProject::gather(GoodDefinition const& good, const fixed_point_t quantity) {
	goods_gathered[&good] += quantity;
}

bool ConstructionProject::is_everything_gathered() const {
	return std::all_of(goods_needed.begin(), goods_needed.end(), [this](auto const& needed) -> bool {
		return get_missing_quantity(*needed.first) <= 0;
	});
}

fixed_point_t ConstructionProject::get_gathered_proportion() const {
	if (goods_needed.empty()) {
		return 1;
	}
	fixed_point_t sum = 0;
	for (auto const& [good, needed] : goods_needed) {
		sum += needed > 0 ? 1 - get_missing_quantity(*good) / needed : fixed_point_t::_1;
	}
	return sum / static_cast<int32_t>(goods_needed.size());
}
