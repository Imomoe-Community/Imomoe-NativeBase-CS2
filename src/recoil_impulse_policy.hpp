// Copyright (C) 2026 Mai Ooizumi
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <cmath>
#include <cstdint>
#include <optional>

namespace funrounds::native::detail {

struct ShotScope {
    unsigned depth{};
    std::int32_t weapon{-1};
    const void* time{};

    void leave() noexcept {
        if (depth && --depth == 0) *this = {};
    }

    bool matches(const void* impulseTime) const noexcept {
        return depth == 1 && weapon != -1 && time && time == impulseTime;
    }
};

inline std::optional<float> ScaleImpulse(float magnitude, float factor) noexcept {
    if (!std::isfinite(factor) || factor == 1.0F) return std::nullopt;
    const float scaled = magnitude * factor;
    return std::isfinite(scaled) ? std::optional{scaled} : std::nullopt;
}

} // namespace funrounds::native::detail
