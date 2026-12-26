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

enum class HudLifetime { Life, Connection };

constexpr bool IsHudLifeEvent(HudCloseReason reason) {
    return reason == HudCloseReason::Death || reason == HudCloseReason::TeamChange || reason == HudCloseReason::PawnChange;
}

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
    HudLifetime lifetime{HudLifetime::Life};

    bool ClosesOnSlotEvent(int slot, HudCloseReason reason) const {
        return connection.slot == slot && (!IsHudLifeEvent(reason) || lifetime == HudLifetime::Life);
    }

    template<class Team, class Pawn, class EntityExists>
    std::optional<HudCloseReason> Expired(const std::optional<HudConnection>& current,
                                          Team currentTeam, Pawn currentPawn, EntityExists entityExists) const {
        if (current != connection) return HudCloseReason::Disconnect;
        if (lifetime == HudLifetime::Life) {
            if (currentTeam() != team) return HudCloseReason::TeamChange;
            if (currentPawn() != pawn) return HudCloseReason::PawnChange;
        }
        if (!entityExists()) return HudCloseReason::EntityRemoved;
        return std::nullopt;
    }
};

class HudLeases {
public:
    bool Add(HudLayout layout) {
        // Source 2 sends only the low ten serial bits. Never issue the same wire ID twice
        // within one map lifecycle: a late message could otherwise hit a new layout.
        if (!issuedWires_.insert(layout.wire).second) return false;
        layouts_.emplace(layout.id, layout);
        return true;
    }

    void ClearIssuedWires() {
        issuedWires_.clear();
        for (const auto& entry : layouts_) {
            issuedWires_.insert(entry.second.wire);
        }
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

template<class Click, class Closed>
class HudOwners {
public:
    void Register(HudOwnerId id, Click click, Closed closed) {
        owners_.emplace(id, Owner{click, closed});
    }

    bool CanOpen(HudOwnerId id) const {
        const auto owner = owners_.find(id);
        return owner != owners_.end() && !owner->second.closing;
    }

    Click ClickFor(HudOwnerId id) const {
        const auto owner = owners_.find(id);
        return owner != owners_.end() && !owner->second.closing ? owner->second.click : nullptr;
    }

    template<class Invoke>
    void NotifyClosed(HudOwnerId id, Invoke invoke) {
        const auto owner = owners_.find(id);
        if (owner == owners_.end() || owner->second.suppressClosed || !owner->second.closed) return;
        const bool wasNotifying = owner->second.notifyingClosed;
        owner->second.notifyingClosed = true;
        const auto restore = [&] {
            const auto current = owners_.find(id);
            if (current != owners_.end()) current->second.notifyingClosed = wasNotifying;
        };
        try {
            invoke(owner->second.closed);
        } catch (...) {
            restore();
            throw;
        }
        restore();
    }

    template<class Close>
    void Unregister(HudOwnerId id, const HudLeases& layouts, Close close) {
        const auto owner = owners_.find(id);
        if (owner == owners_.end()) return;
        if (owner->second.closing) {
            owner->second.suppressClosed = true;
            return; // The outer unregister still owns retirement.
        }
        owner->second.closing = true;
        owner->second.suppressClosed = owner->second.notifyingClosed;
        while (const auto hud = layouts.First([id](const auto& item) { return item.owner == id; })) {
            close(*hud);
        }
        owners_.erase(id);
    }

    template<class Create, class CurrentConnection, class Discard>
    std::optional<std::int32_t> CreateBoundEntity(HudOwnerId id, const HudConnection& initial,
                                                   Create create, CurrentConnection current, Discard discard) const {
        if (!CanOpen(id)) return std::nullopt;
        const auto entity = create();
        if (!entity) return std::nullopt;
        // Creation dispatches engine listeners synchronously before the entity is spawned.
        if (!CanOpen(id) || current() != initial) {
            discard(*entity);
            return std::nullopt;
        }
        return entity;
    }

    void Clear() { owners_.clear(); }

private:
    struct Owner {
        Click click;
        Closed closed;
        bool closing{};
        bool suppressClosed{};
        bool notifyingClosed{};
    };
    std::map<HudOwnerId, Owner> owners_;
};

} // namespace funrounds::native::detail
