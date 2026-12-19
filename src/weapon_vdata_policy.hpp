// Copyright (C) 2026 Mai Ooizumi
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <optional>

namespace funrounds::native::detail {

inline constexpr std::uint32_t kWeaponVDataNumBulletsBit = 1u << 0;
inline constexpr std::uint32_t kWeaponVDataDamageBit = 1u << 1;
inline constexpr std::uint32_t kWeaponVDataHeadshotMultiplierBit = 1u << 2;
inline constexpr std::uint32_t kWeaponVDataArmorRatioBit = 1u << 3;
inline constexpr std::uint32_t kWeaponVDataPenetrationBit = 1u << 4;
inline constexpr std::uint32_t kWeaponVDataRangeBit = 1u << 5;
inline constexpr std::uint32_t kWeaponVDataRangeModifierBit = 1u << 6;
inline constexpr std::uint32_t kAllWeaponVDataBits = (1u << 7) - 1u;
inline constexpr std::uint32_t kWeaponVDataSpreadBit = 1u << 7;

// FX_FireBullets has room for 16 pellets in its per-shot stack arrays.
inline constexpr std::int32_t kMinWeaponNumBullets = 1;
inline constexpr std::int32_t kMaxWeaponNumBullets = 16;
inline constexpr float kMinWeaponSpreadScale = 0.0f;
inline constexpr float kMaxWeaponSpreadScale = 10.0f;

struct WeaponVDataSnapshot {
    std::int32_t numBullets{}, damage{};
    float headshotMultiplier{}, armorRatio{}, penetration{}, range{}, rangeModifier{};
    std::array<float, 2> spread{};
};

inline std::optional<float> SanitizeWeaponSpreadScale(float scale) noexcept {
    if (!std::isfinite(scale) || scale < kMinWeaponSpreadScale || scale > kMaxWeaponSpreadScale) {
        return std::nullopt;
    }
    return scale;
}

inline bool ApplyWeaponSpreadScale(const std::array<float, 2>& original, float scale,
                                   std::array<float, 2>& outSpread) noexcept {
    const auto sanitized = SanitizeWeaponSpreadScale(scale);
    if (!sanitized) return false;
    const float first = original[0] * *sanitized;
    const float second = original[1] * *sanitized;
    if (!std::isfinite(first) || !std::isfinite(second)) return false;
    outSpread = {first, second};
    return outSpread != original;
}

inline std::uint32_t SanitizeWeaponVDataOverride(std::uint32_t requestedMask, const WeaponVDataSnapshot& candidate,
                                                 WeaponVDataSnapshot& outValues) noexcept {
    auto mask = requestedMask & kAllWeaponVDataBits;
    outValues = candidate;
    outValues.numBullets = std::clamp(candidate.numBullets, kMinWeaponNumBullets, kMaxWeaponNumBullets);
    outValues.damage = std::clamp(candidate.damage, 0, 32768);
    const auto check = [&](std::uint32_t bit, float value, float low, float high) {
        if (!std::isfinite(value) || value < low || value > high) mask &= ~bit;
    };
    check(kWeaponVDataHeadshotMultiplierBit, candidate.headshotMultiplier, 0.0f, 100.0f);
    check(kWeaponVDataArmorRatioBit, candidate.armorRatio, 0.0f, 10.0f);
    check(kWeaponVDataPenetrationBit, candidate.penetration, 0.0f, 100.0f);
    check(kWeaponVDataRangeBit, candidate.range, 1.0f, 32768.0f);
    check(kWeaponVDataRangeModifierBit, candidate.rangeModifier, 0.0f, 1.0f);
    return mask;
}

} // namespace funrounds::native::detail
