#pragma once

#include <cstdint>

namespace OpenVic {
	// Who decides on a construction project and pays for it, which the ruling party can allow or forbid separately.
	enum struct project_sponsor_t : std::uint8_t { GOVERNMENT, CAPITALISTS };
}
