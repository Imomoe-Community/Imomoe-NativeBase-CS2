// Copyright (C) 2026 Mai Ooizumi
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <unordered_map>

namespace funrounds::native::factions {

using Table = std::unordered_map<std::int32_t, std::int32_t>;

inline std::optional<Table> Build(std::span<const std::int32_t> handles,
                                  std::span<const std::int32_t> factions, auto isLivePawn) {
    if (handles.size() != factions.size()) return std::nullopt;
    Table table;
    for (std::size_t i = 0; i < handles.size(); ++i) {
        if (factions[i] > 0 && isLivePawn(handles[i])) table[handles[i]] = factions[i];
    }
    return table;
}

// No result leaves the original predicate in charge, including its ConVar rules.
inline std::optional<bool> Enemy(const Table& table, std::int32_t a, std::int32_t b) noexcept {
    if (a == -1 || b == -1) return std::nullopt;
    if (a == b) return false;
    const auto first = table.find(a);
    const auto second = table.find(b);
    if (first == table.end() && second == table.end()) return std::nullopt;
    return first == table.end() || second == table.end() || first->second != second->second;
}

} // namespace funrounds::native::factions
