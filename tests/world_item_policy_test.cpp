// Copyright (C) 2026 Mai Ooizumi
// SPDX-License-Identifier: AGPL-3.0-or-later

#include <cstdlib>
#include <iostream>
#include <source_location>

#include "world_item_policy.hpp"

namespace {

void require(bool condition, const std::source_location& location = std::source_location::current()) {
    if (!condition) {
        std::cerr << "world item policy check failed at line " << location.line() << '\n';
        std::abort();
    }
}

} // namespace

int main() {
    using namespace funrounds::native;
    using namespace funrounds::native::detail;

    require(IsKnifeClassname("weapon_knife"));
    require(IsKnifeClassname("weapon_knife_t"));
    require(!IsKnifeClassname("weapon_knife_karambit"));
    require(!IsKnifeClassname("weapon_ak47"));
    require(!IsKnifeClassname(""));

    // Knife econ validation admits CT/T, existing skin knives, and future IDs.
    require(MatchesWorldItemDefinition(42, "weapon_knife", false, {}));
    require(MatchesWorldItemDefinition(59, "weapon_knife_t", false, {}));
    require(MatchesWorldItemDefinition(500, "weapon_knife", false, {}));
    require(MatchesWorldItemDefinition(599, "weapon_knife", false, {}));
    require(!MatchesWorldItemDefinition(0, "weapon_knife", false, {}));
    require(!MatchesWorldItemDefinition(7, "weapon_ak47", false, {}));
    require(!MatchesWorldItemDefinition(500, "", false, {}));

    // Grenade econ validation checks exact expected classname.
    require(MatchesWorldItemDefinition(44, "weapon_hegrenade", true, "weapon_hegrenade"));
    require(!MatchesWorldItemDefinition(0, "weapon_hegrenade", true, "weapon_hegrenade"));
    require(!MatchesWorldItemDefinition(44, "weapon_flashbang", true, "weapon_hegrenade"));
    require(!MatchesWorldItemDefinition(44, "weapon_hegrenade", true, ""));

    constexpr std::uint32_t kKnifeType = 0;
    constexpr std::uint32_t kGrenadeType = 9;
    require(MatchesSpawnedWorldItem("weapon_knife", kKnifeType, false, {}, kKnifeType, kGrenadeType));
    require(MatchesSpawnedWorldItem("weapon_knife_t", kKnifeType, false, {}, kKnifeType, kGrenadeType));
    require(!MatchesSpawnedWorldItem("weapon_knife", kGrenadeType, false, {}, kKnifeType, kGrenadeType));
    require(!MatchesSpawnedWorldItem("weapon_ak47", kKnifeType, false, {}, kKnifeType, kGrenadeType));

    require(MatchesSpawnedWorldItem("weapon_hegrenade", kGrenadeType, true, "weapon_hegrenade", kKnifeType, kGrenadeType));
    require(!MatchesSpawnedWorldItem("weapon_hegrenade", kKnifeType, true, "weapon_hegrenade", kKnifeType, kGrenadeType));
    require(!MatchesSpawnedWorldItem("weapon_flashbang", kGrenadeType, true, "weapon_hegrenade", kKnifeType, kGrenadeType));

    require(GrenadeKindIndex(grenade::Kind::Smoke) == 0);
    require(GrenadeKindIndex(grenade::Kind::Molotov) == 1);
    require(GrenadeKindIndex(grenade::Kind::Incendiary) == 2);
    require(GrenadeKindIndex(grenade::Kind::He) == 3);
    require(GrenadeKindIndex(grenade::Kind::Flash) == 4);
    require(GrenadeKindIndex(grenade::Kind::Decoy) == 5);
    require(GrenadeKindIndex(static_cast<grenade::Kind>(0)) == kGrenadeKindCount);
    require(GrenadeKindIndex(static_cast<grenade::Kind>(7)) == kGrenadeKindCount);
    static_assert(kGrenadeKindCount == 6);
    return 0;
}
