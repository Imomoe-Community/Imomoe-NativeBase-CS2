// Copyright (C) 2026 Mai Ooizumi
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "weapon_vdata_policy.hpp"

namespace funrounds::native::detail {

struct WeaponVDataFrame {
    void* vdata{};
    WeaponVDataSnapshot original{}, written{};
    std::uint32_t appliedMask{};
    unsigned nested{};

    bool busy() const noexcept { return vdata || nested; }

    void enter(auto query) noexcept {
        if (busy()) {
            ++nested;
            return;
        }
        // A consumer may fire again or request detach while answering the query.
        ++nested;
        try {
            query();
        } catch (...) {
            // No shared field has been written when a query throws.
        }
        --nested;
    }

    void apply(void* data, std::uint32_t mask, const WeaponVDataSnapshot& before,
               const WeaponVDataSnapshot& after, auto write) noexcept {
        if (!mask) return;
        vdata = data;
        original = before;
        written = after;
        appliedMask = mask;
        write(vdata, appliedMask, written);
    }

    void leave(auto write) noexcept {
        if (nested) {
            --nested;
        } else if (vdata) {
            write(vdata, appliedMask, original);
            *this = {};
        }
    }
};

bool ShutdownWeaponVDataOverride() noexcept;
void ResetWeaponVDataOverrideMetadata() noexcept;

} // namespace funrounds::native::detail
