// Copyright (C) 2026 Mai Ooizumi
// SPDX-License-Identifier: AGPL-3.0-or-later

#include <cstdlib>
#include <iostream>
#include <source_location>

#include "player_faction_policy.hpp"

namespace {

void Require(bool condition, const std::source_location& location = std::source_location::current()) {
    if (!condition) {
        std::cerr << "Player faction check failed at line " << location.line() << '\n';
        std::abort();
    }
}

} // namespace

int main() {
    using namespace funrounds::native::factions;
    constexpr std::int32_t a = INT32_MIN + 0x10059, b = 0x2005A, c = 0x2005B, d = 0x2005C;
    constexpr std::int32_t stale = 0x10059, replacement = 0x30059;
    const auto live = [](std::int32_t h) { return h == a || h == b || h == c || h == d; };
    const std::int32_t handles[]{-1, stale, a, b, a, c, d, b};
    const std::int32_t ids[]{1, 3, 2, 1, 1, 2, 0, -2};
    Require(!Build(handles, {}, live));
    Require(Build({}, {}, live)->empty());
    const auto table = Build(handles, ids, live);
    Require(table && *table == Table{{a, 1}, {b, 1}, {c, 2}});
    Require(Enemy(*table, a, a) == false);
    Require(Enemy(*table, d, d) == false);
    Require(!Enemy(*table, a, -1));
    Require(!Enemy(*table, d, replacement));
    Require(Enemy(*table, a, b) == false && Enemy(*table, b, a) == false);
    Require(Enemy(*table, a, c) == true && Enemy(*table, c, a) == true);
    Require(Enemy(*table, d, a) == true && Enemy(*table, a, d) == true);
    Require(Enemy(*table, b, replacement) == true);
    Require(!Enemy({}, a, b));
}
