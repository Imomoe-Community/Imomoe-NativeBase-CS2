// Copyright (C) 2026 Mai Ooizumi
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace funrounds::native::detail {

constexpr bool ShouldDispatchPlayerDamage(std::uint64_t flags, std::uint64_t forceDeathFlag) noexcept {
    return (flags & forceDeathFlag) == 0;
}

inline constexpr float kMaxProjectileHeadTraceDistance = 128.0f;
inline constexpr float kProjectileHeadTraceBackoff = 16.0f;

struct ProjectileHeadTraceSegment {
    float start[3]{};
    float end[3]{};
};

inline bool BuildProjectileHeadTraceSegment(const float position[3],
                                            const float direction[3],
                                            float maxDistance,
                                            ProjectileHeadTraceSegment& out) noexcept {
    if (!position || !direction || !std::isfinite(maxDistance) || maxDistance <= 0.0f) {
        return false;
    }
    for (int i = 0; i < 3; ++i) {
        if (!std::isfinite(position[i]) || !std::isfinite(direction[i])) {
            return false;
        }
    }
    const double lengthSq = static_cast<double>(direction[0]) * direction[0] +
                            static_cast<double>(direction[1]) * direction[1] +
                            static_cast<double>(direction[2]) * direction[2];
    if (!(lengthSq > 0.0) || !std::isfinite(lengthSq)) {
        return false;
    }
    const double invLength = 1.0 / std::sqrt(lengthSq);
    const float clampedDistance = std::min(maxDistance, kMaxProjectileHeadTraceDistance);
    for (int i = 0; i < 3; ++i) {
        const float unitDir = static_cast<float>(static_cast<double>(direction[i]) * invLength);
        out.start[i] = position[i] - unitDir * kProjectileHeadTraceBackoff;
        out.end[i] = position[i] + unitDir * clampedDistance;
        if (!std::isfinite(out.start[i]) || !std::isfinite(out.end[i])) {
            return false;
        }
    }
    return true;
}

} // namespace funrounds::native::detail
