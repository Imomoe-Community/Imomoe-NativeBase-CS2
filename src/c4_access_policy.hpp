// Copyright (C) 2026 Mai Ooizumi
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <cstdint>
#include <string_view>

namespace funrounds::native::detail {

constexpr bool IsDefuserEntityClassname(std::string_view classname) noexcept {
    return classname == "item_cutters" || classname == "item_defuser";
}

struct SelectBombTargetScope {
    void* rules{};
    std::uint8_t previous{};
    bool active{};
    unsigned nested{};

    bool Enter(void* currentRules, std::uint8_t currentValue) noexcept {
        if (active) {
            ++nested;
            return false;
        }
        if (!currentRules || currentValue != 0) {
            return false;
        }
        rules = currentRules;
        previous = currentValue;
        active = true;
        nested = 0;
        return true;
    }

    bool Leave(void* currentRules, void*& outRules, std::uint8_t& outPrevious) noexcept {
        if (nested > 0) {
            --nested;
            return false;
        }
        if (!active) {
            return false;
        }
        const bool shouldRestore = (currentRules == rules);
        outRules = rules;
        outPrevious = previous;
        *this = {};
        return shouldRestore;
    }
};

} // namespace funrounds::native::detail
