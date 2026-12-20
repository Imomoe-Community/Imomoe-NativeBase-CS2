// Copyright (C) 2026 Mai Ooizumi
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "c4_access_policy.hpp"

#include <cstdint>
#include <cstdlib>

using funrounds::native::detail::IsDefuserEntityClassname;
using funrounds::native::detail::SelectBombTargetScope;

namespace {

void Require(bool condition) {
    if (!condition) {
        std::abort();
    }
}

} // namespace

int main() {
    Require(IsDefuserEntityClassname("item_cutters"));
    Require(IsDefuserEntityClassname("item_defuser"));
    Require(!IsDefuserEntityClassname("weapon_c4"));
    Require(!IsDefuserEntityClassname(""));
    Require(!IsDefuserEntityClassname("item_cutters_extra"));

    int rulesA = 0;
    int rulesB = 0;
    void* restoreRules = nullptr;
    std::uint8_t restoreValue = 99;

    // Bomb map (already 1): never enters swap scope.
    SelectBombTargetScope scope;
    Require(!scope.Enter(&rulesA, 1));
    Require(!scope.active);
    Require(!scope.Leave(&rulesA, restoreRules, restoreValue));

    // Null rules: ignored.
    Require(!scope.Enter(nullptr, 0));
    Require(!scope.active);

    // Hostage map (0): enters once, tracks nested calls (even non-C4), restores on outer leave.
    Require(scope.Enter(&rulesA, 0));
    Require(scope.active);
    Require(!scope.Enter(nullptr, 0));
    Require(scope.nested == 1);
    Require(!scope.Leave(&rulesA, restoreRules, restoreValue));
    Require(scope.active && scope.nested == 0);
    Require(scope.Leave(&rulesA, restoreRules, restoreValue));
    Require(restoreRules == &rulesA && restoreValue == 0);
    Require(!scope.active && scope.nested == 0);

    // Replaced GameRules instance: clears scope without restoring onto stale pointer.
    Require(scope.Enter(&rulesA, 0));
    restoreRules = nullptr;
    Require(!scope.Leave(&rulesB, restoreRules, restoreValue));
    Require(!scope.active);

    // Extra leave is a no-op.
    Require(!scope.Leave(&rulesA, restoreRules, restoreValue));
    return 0;
}
