// Copyright (C) 2026 Mai Ooizumi
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <array>
#include <cstddef>

#include "weapon_vdata_policy.hpp"

namespace funrounds::native::detail {

struct WeaponVDataFrame {
    static constexpr std::size_t kCapacity = 8;
    struct Entry {
        void* vdata{};
        WeaponVDataSnapshot original{}, written{};
        std::uint32_t appliedMask{};
    };
    std::array<Entry, kCapacity> entries{};
    std::size_t depth{};
    bool querying{};

    bool busy() const noexcept { return depth > 0 || querying; }

    void enter(auto write, auto query) noexcept {
        // Even an ineligible or over-capacity child must see stock VData.
        if (depth > 0 && depth <= kCapacity) {
            const auto& parent = entries[depth - 1];
            if (parent.appliedMask) write(parent.vdata, parent.appliedMask, parent.original);
        }
        if (depth < kCapacity) entries[depth] = {};
        ++depth;
        if (!querying && depth <= kCapacity) {
            querying = true;
            try {
                query();
            } catch (...) {
                // A failed query leaves this fire call on its original values.
            }
            querying = false;
        }
    }

    void apply(void* data, std::uint32_t mask, const WeaponVDataSnapshot& before,
               const WeaponVDataSnapshot& after, auto write) noexcept {
        if (!mask || depth == 0 || depth > kCapacity) return;
        entries[depth - 1] = {data, before, after, mask};
        write(data, mask, after);
    }

    void leave(auto write) noexcept {
        if (depth == 0) return;
        --depth;
        if (depth < kCapacity) {
            const auto current = entries[depth];
            entries[depth] = {};
            if (current.appliedMask) write(current.vdata, current.appliedMask, current.original);
        }
        if (depth > 0 && depth <= kCapacity) {
            const auto& parent = entries[depth - 1];
            if (parent.appliedMask) write(parent.vdata, parent.appliedMask, parent.written);
        }
    }
};

bool ShutdownWeaponVDataOverride() noexcept;
void ResetWeaponVDataOverrideMetadata() noexcept;

} // namespace funrounds::native::detail
