#include "openvic-simulation/map/MapDefinition.hpp"

#include <algorithm>
#include <cstdint>
#include <string_view>
#include <vector>

#include <snitch/snitch.hpp>

using namespace OpenVic;

namespace {
	/* S is a source, M where a tributary merges, B where a branch splits off, digits are river colours and . is land. */
	memory::vector<memory::vector<RiverSegment>> trace(std::vector<std::string_view> const& rows) {
		std::vector<uint8_t> pixels;
		for (std::string_view row : rows) {
			for (char character : row) {
				pixels.push_back(
					character == 'S' ? 0 : character == 'M' ? 1 : character == 'B' ? 2 : character == '.' ? 255 : character - '0'
				);
			}
		}
		return trace_rivers(pixels, { static_cast<int32_t>(rows.front().size()), static_cast<int32_t>(rows.size()) });
	}

	bool has_points(RiverSegment const& segment, std::vector<ivec2_t> const& points) {
		return std::ranges::equal(segment.get_points(), points);
	}
}

TEST_CASE("Rivers are followed to their end", "[RiverTracing]") {
	const auto rivers = trace({
		"S333..",
		"...3..",
		"...333"
	});
	REQUIRE(rivers.size() == 1);
	REQUIRE(rivers[0].size() == 1);
	CHECK(rivers[0][0].size == 2);
	CHECK(has_points(rivers[0][0], { { 0, 0 }, { 3, 0 }, { 3, 2 }, { 5, 2 } }));
}

TEST_CASE("Rivers are split where their size changes", "[RiverTracing]") {
	const auto rivers = trace({ "S334455" });
	REQUIRE(rivers.size() == 1);
	REQUIRE(rivers[0].size() == 3);
	CHECK(rivers[0][0].size == 2);
	CHECK(rivers[0][1].size == 3);
	CHECK(rivers[0][2].size == 4);
	CHECK(has_points(rivers[0][0], { { 0, 0 }, { 3, 0 } }));
	CHECK(has_points(rivers[0][1], { { 3, 0 }, { 5, 0 } }));
	CHECK(has_points(rivers[0][2], { { 5, 0 }, { 6, 0 } }));
}

TEST_CASE("Tributaries don't cut off the river they flow into", "[RiverTracing]") {
	// Once with the tributary's source found first, and once with the river's
	const auto tributary_first = trace({
		"..S...",
		"..3...",
		"..M...",
		"S44444"
	});
	REQUIRE(tributary_first.size() == 2);
	CHECK(has_points(tributary_first[0][0], { { 2, 0 }, { 2, 3 } }));
	REQUIRE(tributary_first[1].size() == 1);
	CHECK(has_points(tributary_first[1][0], { { 0, 3 }, { 5, 3 } }));

	const auto river_first = trace({
		"S44444",
		"..M...",
		"..3...",
		"..S..."
	});
	REQUIRE(river_first.size() == 2);
	REQUIRE(river_first[0].size() == 1);
	CHECK(has_points(river_first[0][0], { { 0, 0 }, { 5, 0 } }));
	CHECK(has_points(river_first[1][0], { { 2, 3 }, { 2, 0 } }));
}

TEST_CASE("Branches are followed as well as the river they leave", "[RiverTracing]") {
	const auto rivers = trace({
		"S55555",
		"..B...",
		"..3...",
		"..3..."
	});
	REQUIRE(rivers.size() == 1);
	REQUIRE(rivers[0].size() == 2);
	CHECK(rivers[0][0].size == 4);
	CHECK(has_points(rivers[0][0], { { 0, 0 }, { 5, 0 } }));
	CHECK(rivers[0][1].size == 2);
	CHECK(has_points(rivers[0][1], { { 2, 0 }, { 2, 3 } }));
}

TEST_CASE("Unusual river images", "[RiverTracing]") {
	SECTION("Loops end") {
		const auto rivers = trace({
			"S3333",
			"..3.3",
			"..333"
		});
		REQUIRE(rivers.size() == 1);
		CHECK(!rivers[0].empty());
	}
	SECTION("A source without a river is skipped") {
		CHECK(trace({ "S...", "...." }).empty());
	}
	SECTION("Too few pixels") {
		CHECK(trace_rivers({}, { 4, 4 }).empty());
	}
}
