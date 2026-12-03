#pragma once

#include <cstddef>

#include "oq_electricity_tariff_schedule.h"

namespace oq_electricity_tariffs {

inline constexpr size_t kResponseBytes = 8192;
inline constexpr size_t kJsonArenaBytes = 16384;

// The parser has its own translation unit to keep the Xtensa literal pools within range.
bool parse_price_series(const char* body, size_t size, uint8_t* arena, size_t arena_size, Window window,
                        Schedule& candidate);

}  // namespace oq_electricity_tariffs
