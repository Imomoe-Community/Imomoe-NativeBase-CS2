// Copyright (C) 2026 Mai Ooizumi
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <algorithm>
#include <cstdint>
#include <map>
#include <optional>
#include <unordered_set>

namespace funrounds::native::detail {

enum class HudId : std::uint64_t {};
enum class HudOwnerId : std::uint64_t {};

enum class HudCloseReason : std::int32_t {
    Explicit, Replaced, Death, TeamChange, PawnChange, Disconnect, MapEnd, OwnerUnload, ProviderUnload, EntityRemoved,
};

struct HudConnection {
    int slot;
    std::uint64_t session;
    std::uint64_t map;
    std::int32_t controller;

    bool operator==(const HudConnection&) const = default;
};

struct HudLayout {
    HudId id;
    HudOwnerId owner;
    HudConnection connection;
    std::int32_t pawn;
    int team;
    std::int32_t entity;
    std::uint32_t wire;
    bool captured{};
};

class HudLeases {
public:
    bool Add(HudLayout layout) {
        // Source 2 sends only the low ten serial bits. Never issue the same wire ID twice
        // in this load, even across maps: a late message could otherwise hit a new layout.
        if (!issuedWires_.insert(layout.wire).second) return false;
        layouts_.emplace(layout.id, layout);
        return true;
    }

    HudLayout* Find(HudId id) {
        const auto it = layouts_.find(id);
        return it == layouts_.end() ? nullptr : &it->second;
    }

    template<class Predicate>
    std::optional<HudId> First(Predicate predicate) const {
        const auto it = std::ranges::find_if(layouts_, [&](const auto& item) { return predicate(item.second); });
        return it == layouts_.end() ? std::nullopt : std::optional{it->first};
    }

    std::optional<HudId> CaptureFor(const HudConnection& connection) const {
        return First([&](const HudLayout& layout) {
            return layout.captured && layout.connection == connection;
        });
    }

    std::optional<HudId> ClickFor(const HudConnection& connection, std::uint32_t wire) const {
        return First([&](const HudLayout& layout) {
            return layout.captured && layout.connection == connection && layout.wire == wire;
        });
    }

    std::optional<HudLayout> Take(HudId id) {
        auto node = layouts_.extract(id);
        if (node.empty()) return std::nullopt;
        return node.mapped();
    }

private:
    std::map<HudId, HudLayout> layouts_;
    std::unordered_set<std::uint32_t> issuedWires_;
};

} // namespace funrounds::native::detail
