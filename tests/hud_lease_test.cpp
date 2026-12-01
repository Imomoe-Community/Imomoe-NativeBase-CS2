// Copyright (C) 2026 Mai Ooizumi
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "hud_leases.hpp"

using namespace funrounds::native::detail;

int main() {
    HudLeases leases;
    constexpr auto interactive = HudId{1};
    constexpr auto passive = HudId{2};
    constexpr auto next = HudId{3};
    constexpr HudConnection first{4, 10, 1, 0x10005};
    constexpr HudConnection reconnected{4, 11, 1, 0x10005};
    constexpr HudConnection nextMap{4, 10, 2, 0x10005};
    constexpr HudConnection otherPlayer{5, 10, 1, 0x10006};
    if (!leases.Add({interactive, HudOwnerId{42}, first, 101, 2, 12, 120}) ||
        !leases.Add({passive, HudOwnerId{43}, first, 101, 2, 13, 121})) return 1;

    if (leases.CaptureFor(first) != std::nullopt || leases.ClickFor(first, 120) != std::nullopt) return 2;
    leases.Find(interactive)->captured = true;
    if (leases.CaptureFor(first) != interactive || leases.ClickFor(first, 120) != interactive ||
        leases.ClickFor(first, 121) != std::nullopt || leases.ClickFor(first, 65535) != std::nullopt ||
        leases.ClickFor(reconnected, 120) != std::nullopt || leases.ClickFor(nextMap, 120) != std::nullopt ||
        leases.ClickFor(otherPlayer, 120) != std::nullopt) return 3;

    leases.Find(interactive)->captured = false;
    if (leases.ClickFor(first, 120) != std::nullopt || leases.CaptureFor(first) != std::nullopt) return 4;
    leases.Find(interactive)->captured = true;
    const auto closed = leases.Take(interactive);
    if (!closed || !closed->captured || leases.Take(interactive) || leases.Find(interactive) ||
        leases.ClickFor(first, 120) != std::nullopt || !leases.Find(passive)) return 5;
    if (leases.Add({next, HudOwnerId{42}, reconnected, 102, 2, 14, 120})) return 6;
    if (!leases.Add({next, HudOwnerId{42}, reconnected, 102, 2, 15, 122, true}) ||
        leases.ClickFor(reconnected, 122) != next || leases.ClickFor(first, 122) != std::nullopt) return 7;
}
