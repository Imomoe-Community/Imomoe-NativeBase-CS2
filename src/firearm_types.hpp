// Copyright (C) 2026 Mai Ooizumi
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <algorithm>
#include <array>
#include <cstdint>

namespace funrounds::native::detail {

struct FirearmTypes {
    static constexpr std::array names{
        "WEAPONTYPE_PISTOL", "WEAPONTYPE_SUBMACHINEGUN", "WEAPONTYPE_SHOTGUN",
        "WEAPONTYPE_RIFLE", "WEAPONTYPE_SNIPER_RIFLE", "WEAPONTYPE_MACHINEGUN",
    };
    std::array<std::uint32_t, names.size()> values{};

    bool resolve();
    bool contains(std::uint32_t type) const noexcept {
        return std::ranges::find(values, type) != values.end();
    }
};

} // namespace funrounds::native::detail
