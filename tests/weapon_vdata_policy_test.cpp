// Copyright (C) 2026 Mai Ooizumi
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "weapon_vdata.hpp"

#include <cstdlib>
#include <limits>

using namespace funrounds::native::detail;

int main() {
    WeaponVDataSnapshot candidate{8, 42, 4.0f, 2.0f, 3.0f, 8192.0f, 0.98f}, out{};
    for (int pellets : {std::numeric_limits<int>::min(), -1, 0, 17, 999, std::numeric_limits<int>::max()}) {
        candidate.numBullets = pellets;
        if (SanitizeWeaponVDataOverride(1u, candidate, out) != 1u || out.numBullets != (pellets < 1 ? 1 : 16)) return 1;
    }
    for (int pellets = 1; pellets <= 16; ++pellets) {
        candidate.numBullets = pellets;
        if (SanitizeWeaponVDataOverride(1u, candidate, out) != 1u || out.numBullets != pellets) return 2;
    }
    for (int damage : {-1, 0, 42, 32768, 32769}) {
        candidate.damage = damage;
        if (SanitizeWeaponVDataOverride(2u, candidate, out) != 2u || out.damage != std::clamp(damage, 0, 32768)) return 3;
    }

    struct FloatCase {
        float WeaponVDataSnapshot::*member;
        std::uint32_t bit;
        float low, high;
    };
    constexpr FloatCase fields[]{
        {&WeaponVDataSnapshot::headshotMultiplier, 1u << 2, 0.0f, 100.0f},
        {&WeaponVDataSnapshot::armorRatio,         1u << 3, 0.0f, 10.0f},
        {&WeaponVDataSnapshot::penetration,        1u << 4, 0.0f, 100.0f},
        {&WeaponVDataSnapshot::range,              1u << 5, 1.0f, 32768.0f},
        {&WeaponVDataSnapshot::rangeModifier,      1u << 6, 0.0f, 1.0f},
    };
    const auto inf = std::numeric_limits<float>::infinity();
    for (const auto& f : fields) {
        auto shot = candidate;
        for (float value : {std::nextafter(f.low, -inf), std::nextafter(f.high, inf),
                            std::numeric_limits<float>::quiet_NaN(), -inf, inf}) {
            shot.*f.member = value;
            if (SanitizeWeaponVDataOverride(~0u, shot, out) != (kAllWeaponVDataBits & ~f.bit)) return 4;
        }
        for (float value : {f.low, f.high, candidate.*f.member}) {
            shot.*f.member = value;
            if (SanitizeWeaponVDataOverride(~0u, shot, out) != kAllWeaponVDataBits || out.*f.member != value) return 5;
        }
    }
    if (SanitizeWeaponVDataOverride(~kAllWeaponVDataBits, candidate, out) != 0) return 6;
    if (SanitizeWeaponVDataOverride(0x80000041u, candidate, out) != 0x41u) return 7;

    // Follow one shared profile through an outer fire, including re-entry from the query and the engine.
    WeaponVDataFrame frame;
    WeaponVDataSnapshot shared{2, 42}, before = shared, after = shared;
    after.numBullets = 16;
    int writes = 0, nestedQueries = 0;
    const auto write = [&](void* data, std::uint32_t mask, const WeaponVDataSnapshot& values) {
        if (data != &shared || mask != kWeaponVDataNumBulletsBit) std::abort();
        static_cast<WeaponVDataSnapshot*>(data)->numBullets = values.numBullets;
        ++writes;
    };
    const auto nested = [&] { ++nestedQueries; };
    frame.enter([&] {
        frame.enter(nested);
        frame.leave(write);
        if (!frame.busy() || writes != 0) std::abort();
        frame.apply(&shared, kWeaponVDataNumBulletsBit, before, after, write);
    });
    frame.enter(nested);
    frame.leave(write);
    if (!frame.busy() || shared.numBullets != 16 || nestedQueries != 0 || writes != 1) return 8;
    shared.numBullets = 3; // Restore the captured original even if the engine changed the overridden field.
    shared.damage = 50;
    frame.leave(write);
    if (frame.busy() || shared.numBullets != 2 || shared.damage != 50 || writes != 2) return 9;
    frame.enter([&] { frame.apply(&shared, 0, before, after, write); });
    frame.leave(write);
    if (frame.busy() || writes != 2) return 10;
}
