// Copyright (C) 2026 Mai Ooizumi
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "weapon_vdata.hpp"

#include <cstdlib>
#include <iostream>
#include <limits>

using namespace funrounds::native::detail;

namespace {
void Check(bool condition, const char* message) {
    if (!condition) {
        std::cerr << message << '\n';
        std::exit(1);
    }
}
} // namespace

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

    WeaponVDataFrame frame;
    const auto write = [](void* data, std::uint32_t mask, const WeaponVDataSnapshot& values) {
        Check(mask == kWeaponVDataNumBulletsBit, "only the overridden pellet field should be written");
        static_cast<WeaponVDataSnapshot*>(data)->numBullets = values.numBullets;
    };
    const auto apply = [&](WeaponVDataSnapshot& profile, std::int32_t pellets, std::uint32_t mask = kWeaponVDataNumBulletsBit) {
        auto requested = profile;
        requested.numBullets = pellets;
        frame.apply(&profile, mask, profile, requested, write);
    };

    // Two shooters share one profile. The second may override it or take a stock shot.
    WeaponVDataSnapshot shared{2, 42};
    for (const auto innerMask : {kWeaponVDataNumBulletsBit, 0u}) {
        frame.enter(write, [&] { apply(shared, 16); });
        Check(shared.numBullets == 16, "outer fire should see 16 pellets");
        int queriedPellets = -1;
        frame.enter(write, [&] {
            queriedPellets = shared.numBullets;
            apply(shared, 4, innerMask);
        });
        Check(queriedPellets == 2, "nested fire must query the stock pellet count");
        Check(shared.numBullets == (innerMask ? 4 : 2), "nested fire must see its own pellet count");
        frame.leave(write);
        Check(frame.busy() && shared.numBullets == 16, "outer fire must resume with 16 pellets");
        frame.leave(write);
        Check(!frame.busy() && shared.numBullets == 2, "outer return must restore stock");
    }

    // A fire initiated inside the consumer's query must not ask the consumer again.
    frame.enter(write, [&] {
        frame.enter(write, [] { Check(false, "the policy query must not recurse"); });
        Check(shared.numBullets == 2, "a fire from inside the query must use stock VData");
        frame.leave(write);
        Check(frame.busy() && shared.numBullets == 2, "the original query must remain active");
        apply(shared, 16);
    });
    Check(shared.numBullets == 16, "the original query must still be able to override");
    frame.leave(write);
    Check(!frame.busy() && shared.numBullets == 2, "recursive query entry and return must balance");

    WeaponVDataSnapshot other{7, 30};
    frame.enter(write, [&] { apply(shared, 16); });
    frame.enter(write, [&] {
        Check(shared.numBullets == 2 && other.numBullets == 7, "both weapon profiles must be stock at nested entry");
        apply(other, 4);
    });
    Check(shared.numBullets == 2 && other.numBullets == 4, "only the nested weapon may be overridden");
    other.numBullets = 3; // Restore overridden fields even if the engine changed them.
    other.damage = 50;
    frame.leave(write);
    Check(other.numBullets == 7 && other.damage == 50 && shared.numBullets == 16,
          "restore the nested weapon's pellets and resume the outer weapon");
    frame.leave(write);
    Check(!frame.busy() && shared.numBullets == 2 && other.numBullets == 7, "both profiles restored after outer return");

    // Overflow fires stay stock until control returns to the last stored entry.
    for (std::size_t i = 0; i < frame.kCapacity; ++i) {
        frame.enter(write, [&] { apply(shared, 16); });
    }
    const auto overCapacity = [] { Check(false, "an over-capacity fire must not invoke the policy"); };
    frame.enter(write, overCapacity);
    frame.enter(write, overCapacity);
    Check(shared.numBullets == 2, "over-capacity fire must see stock");
    frame.leave(write);
    Check(shared.numBullets == 2, "an over-capacity parent must remain stock");
    frame.leave(write);
    Check(shared.numBullets == 16, "the last stored override must resume");
    for (std::size_t i = 0; i < frame.kCapacity; ++i) frame.leave(write);
    Check(!frame.busy() && shared.numBullets == 2, "overflow returns must balance");
}
