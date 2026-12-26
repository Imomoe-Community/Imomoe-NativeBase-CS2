// Copyright (C) 2026 Mai Ooizumi
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "hud_leases.hpp"
#include "hud_hooks.hpp"

#include <stdexcept>

using namespace funrounds::native::detail;

namespace {

bool HudLifetimes() {
    constexpr HudConnection connection{4, 10, 1, 0x10005};
    constexpr HudLayout gameplay{HudId{1}, HudOwnerId{1}, connection, 101, 2, 12, 120};
    constexpr HudLayout menu{HudId{2}, HudOwnerId{2}, connection, 0, 0, 13, 121, false, HudLifetime::Connection};
    for (const auto reason : {HudCloseReason::Death, HudCloseReason::TeamChange, HudCloseReason::PawnChange}) {
        if (!gameplay.ClosesOnSlotEvent(4, reason) || menu.ClosesOnSlotEvent(4, reason)) return false;
    }
    for (const auto reason : {HudCloseReason::Disconnect, HudCloseReason::MapEnd}) {
        if (!gameplay.ClosesOnSlotEvent(4, reason) || !menu.ClosesOnSlotEvent(4, reason) ||
            menu.ClosesOnSlotEvent(5, reason)) return false;
    }

    auto current = connection;
    int team = 2, pawn = 101;
    bool entityExists = true;
    const auto expired = [&](const HudLayout& hud) {
        return hud.Expired(current, [&] { return team; }, [&] { return pawn; }, [&] { return entityExists; });
    };
    pawn = -1; // Dead without a pawn, then respawned / took over a bot.
    if (expired(gameplay) != HudCloseReason::PawnChange || expired(menu)) return false;
    pawn = 102;
    if (expired(gameplay) != HudCloseReason::PawnChange || expired(menu)) return false;
    team = 3;
    if (expired(gameplay) != HudCloseReason::TeamChange || expired(menu)) return false;
    entityExists = false;
    if (expired(menu) != HudCloseReason::EntityRemoved) return false;
    entityExists = true;
    ++current.session;
    return expired(menu) == HudCloseReason::Disconnect;
}

bool ReentrantUnregister(bool explicitClose) {
    HudLeases leases;
    HudOwners<void (*)(), void (*)()> owners;
    constexpr auto owner = HudOwnerId{1};
    constexpr HudConnection connection{0, 1, 1, 1};
    owners.Register(owner, nullptr, +[] {});
    for (std::uint32_t i = 1; i <= 3; ++i) {
        leases.Add({HudId{i}, owner, connection, 2, 2, static_cast<int>(i), i});
    }
    int callbacks = 0;
    int retired = 0;
    bool nestedReturned = false;
    bool valid = true;
    const auto close = [&](this const auto& self, HudId id) -> void {
        if (!leases.Take(id)) {
            valid = false;
            return;
        }
        ++retired;
        owners.NotifyClosed(owner, [&](auto) {
            if (++callbacks != 1 || nestedReturned) {
                valid = false;
                return;
            }
            owners.Unregister(owner, leases, self);
            nestedReturned = true;
        });
    };
    if (explicitClose) close(HudId{1});
    else owners.Unregister(owner, leases, close);
    return valid && retired == 3 && callbacks == 1 && nestedReturned &&
           !owners.CanOpen(owner) && !leases.First([](const auto&) { return true; });
}

bool CreateWithReentrantChange() {
    HudLeases leases;
    HudOwners<void (*)(), void (*)()> owners;
    constexpr auto owner = HudOwnerId{1};
    constexpr auto other = HudOwnerId{2};
    constexpr HudConnection initial{0, 1, 1, 17};
    auto connection = initial;
    owners.Register(owner, nullptr, nullptr);
    owners.Register(other, nullptr, nullptr);
    std::uint32_t removed = 0;
    const auto discard = [&](int entity) { removed |= 1U << entity; };
    const auto read = [&] { return connection; };
    if (owners.CreateBoundEntity(owner, initial, [&] {
            owners.Unregister(owner, leases, [](auto) {});
            return std::optional{1};
        }, read, discard)) return false;
    if (owners.CreateBoundEntity(other, initial, [&] {
            ++connection.session; // Same slot and even the same controller handle.
            return std::optional{2};
        }, read, discard)) return false;
    if (owners.CreateBoundEntity(other, initial, [&] {
            connection = initial;
            ++connection.map;
            return std::optional{3};
        }, read, discard)) return false;
    return removed == 0b1110U &&
           owners.CreateBoundEntity(other, connection, [] { return std::optional{4}; }, read, discard) == 4;
}

bool ThrowingCloseDoesNotPreventLaterRetirement() {
    HudLeases leases;
    HudOwners<void (*)(), void (*)()> owners;
    constexpr auto failing = HudOwnerId{1};
    constexpr auto other = HudOwnerId{2};
    constexpr HudConnection connection{0, 1, 1, 17};
    owners.Register(failing, nullptr, +[] { throw std::runtime_error("consumer failed"); });
    owners.Register(other, nullptr, +[] {});
    if (!leases.Add({HudId{1}, failing, connection, 2, 2, 11, 120}) ||
        !leases.Add({HudId{2}, failing, connection, 2, 2, 12, 121}) ||
        !leases.Add({HudId{3}, other, connection, 2, 2, 13, 122, true})) return false;

    int failures = 0;
    const auto close = [&](HudId id) {
        const auto hud = leases.Take(id);
        if (!hud) return;
        try {
            owners.NotifyClosed(hud->owner, [](auto closed) { closed(); });
        } catch (const std::runtime_error&) {
            ++failures;
        }
    };
    close(HudId{1});
    if (failures != 1) return false;
    owners.Unregister(failing, leases, close);
    return failures == 2 && !owners.CanOpen(failing) && !leases.Find(HudId{2}) &&
           owners.CanOpen(other) && leases.ClickFor(connection, 122) == HudId{3};
}

bool FailedCallbackRemovalRemainsRetryable() {
    HudVirtualAttachment attachment;
    attachment.Track(true);
    bool removeSucceeds = false;
    bool installed = true;
    bool hasOwnedCallback = true;
    bool unhookedBeforeRemoval = false;
    const auto find = [&] { return installed ? 1 : 0; };
    const auto remove = [&](int) {
        if (removeSucceeds) hasOwnedCallback = false;
        return removeSucceeds;
    };
    const auto hasCallbacks = [&](int) { return hasOwnedCallback; };
    const auto unhook = [&] {
        unhookedBeforeRemoval |= hasOwnedCallback;
        installed = false;
        return true;
    };
    if (attachment.Detach(find, remove, hasCallbacks, unhook) || !installed || !hasOwnedCallback) return false;
    removeSucceeds = true;
    return attachment.Detach(find, remove, hasCallbacks, unhook) &&
           !installed && !hasOwnedCallback && !unhookedBeforeRemoval;
}

bool DetachFailureAndRollback() {
    bool present = false;
    int removed = 0;
    int unhooked = 0;
    bool shared = false;
    const auto find = [&] { return present ? 1 : 0; };
    const auto remove = [&](int) { ++removed; return true; };
    const auto hasCallbacks = [&](int) { return shared; };
    const auto unhook = [&] { ++unhooked; present = false; return false; };

    HudVirtualAttachment missing;
    missing.Track(true);
    if (!missing.Detach(find, remove, hasCallbacks, unhook) || removed || unhooked) return false;

    HudVirtualAttachment borrowed;
    borrowed.Track();
    present = true;
    if (!borrowed.Detach(find, remove, hasCallbacks, unhook) || removed != 1 || unhooked) return false;

    HudVirtualAttachment nowShared;
    nowShared.Track(true);
    shared = true;
    if (!nowShared.Detach(find, remove, hasCallbacks, unhook) || removed != 2 || unhooked) return false;
    shared = false;

    HudVirtualAttachment owned;
    owned.Track(true);
    std::array events{true, true, true};
    std::uint32_t visited = 0;
    const auto event = [&](std::size_t i) { visited |= 1U << i; return i != 1; };
    const auto click = [&] { return owned.Detach(find, remove, hasCallbacks, unhook); };
    int maps = 0;
    const auto map = [&] { ++maps; return true; };
    if (DetachHudHooks(events, event, click, map) || visited != 7 || removed != 3 ||
        unhooked != 1 || maps != 1 || present || events != std::array{false, true, false}) return false;
    visited = 0;
    const auto retryEvent = [&](std::size_t i) { visited |= 1U << i; return true; };
    return !DetachHudHooks(events, retryEvent, click, map) && visited == 2 &&
           unhooked == 1 && maps == 2 && events == std::array{false, false, false};
}

bool DetachTransmitAfterEntityFailure() {
    std::mutex mutex;
    std::map<int, int> recipients{{1, -1}, {2, -1}, {3, -1}};
    unsigned visited = 0;
    int unregistered = 0;
    bool listening = true;
    bool unregisteredAfterAll = false;
    const bool clean = DetachHudTransmit(mutex, recipients,
        [&](int handle) {
            visited |= 1U << handle;
            return handle != 2;
        },
        [&] {
            const std::lock_guard lock(mutex);
            unregisteredAfterAll = visited == 0b1110U;
            ++unregistered;
            listening = false;
            recipients.clear();
        });
    return !clean && unregisteredAfterAll && unregistered == 1 && !listening && recipients.empty();
}

} // namespace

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
    // Cross-map wire ID reuse: clearing issued wires after map teardown allows the next map
    // to reuse entity wire IDs while still keeping active layouts protected and rejecting old-map clicks.
    leases.ClearIssuedWires();
    if (leases.Add({HudId{4}, HudOwnerId{42}, nextMap, 103, 2, 16, 122})) return 15; // Active wire still reserved.
    (void)leases.Take(passive);
    (void)leases.Take(next);
    leases.ClearIssuedWires();
    constexpr auto crossMap = HudId{5};
    if (!leases.Add({crossMap, HudOwnerId{42}, nextMap, 104, 2, 17, 120, true}) ||
        leases.ClickFor(nextMap, 120) != crossMap ||
        leases.ClickFor(first, 120) != std::nullopt ||
        leases.ClickFor(reconnected, 120) != std::nullopt) return 16;
    (void)leases.Take(crossMap);
    // Same-map reuse on map 2 must still be rejected until the next map transition.
    if (leases.Add({HudId{6}, HudOwnerId{42}, nextMap, 105, 2, 18, 120})) return 17;
    if (!ReentrantUnregister(false) || !ReentrantUnregister(true)) return 8;
    if (!CreateWithReentrantChange()) return 9;
    if (!DetachFailureAndRollback()) return 10;
    if (!DetachTransmitAfterEntityFailure()) return 11;
    if (!HudLifetimes()) return 12;
    if (!ThrowingCloseDoesNotPreventLaterRetirement()) return 13;
    if (!FailedCallbackRemovalRemainsRetryable()) return 14;
}
