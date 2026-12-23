// Copyright (C) 2026 Mai Ooizumi
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

#include "standard_grenade_policy.hpp"

namespace funrounds::native::detail {

inline constexpr std::size_t kGrenadeKindCount = 6;

constexpr bool IsKnifeClassname(std::string_view classname) noexcept {
    return classname == "weapon_knife" || classname == "weapon_knife_t";
}

constexpr bool MatchesWorldItemDefinition(std::uint16_t definition,
                                          std::string_view econClassname,
                                          bool primeGrenadeAmmo,
                                          std::string_view expectedGrenadeClass) noexcept {
    if (definition == 0) {
        return false;
    }
    if (primeGrenadeAmmo) {
        return !expectedGrenadeClass.empty() && econClassname == expectedGrenadeClass;
    }
    return IsKnifeClassname(econClassname);
}

constexpr bool MatchesSpawnedWorldItem(std::string_view entityClassname,
                                       std::uint32_t weaponType,
                                       bool primeGrenadeAmmo,
                                       std::string_view expectedGrenadeClass,
                                       std::uint32_t knifeType,
                                       std::uint32_t grenadeType) noexcept {
    if (primeGrenadeAmmo) {
        return !expectedGrenadeClass.empty() && entityClassname == expectedGrenadeClass && weaponType == grenadeType;
    }
    return IsKnifeClassname(entityClassname) && weaponType == knifeType;
}

constexpr std::size_t GrenadeKindIndex(grenade::Kind kind) noexcept {
    const auto value = static_cast<std::int32_t>(kind);
    if (!grenade::ValidKind(value)) {
        return kGrenadeKindCount;
    }
    return static_cast<std::size_t>(value - static_cast<std::int32_t>(grenade::Kind::Smoke));
}

} // namespace funrounds::native::detail
