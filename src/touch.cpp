// Copyright (C) 2026 Mai Ooizumi
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "touch.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdio>
#include <cstdint>
#include <memory>
#include <utility>
#include <vector>

#include <polyhook/polyhook.hpp>
#include <plugin_export.h>
#include <s2sdk/s2sdk.hpp>

#include "engine.hpp"

namespace funrounds::native::detail {
namespace {

using TouchCallbacks = std::vector<EntityTouchPreCallback>;
using TouchCallbackSnapshot = std::shared_ptr<const TouchCallbacks>;
using TouchCallbackSlot = std::atomic<TouchCallbackSnapshot>;

struct TouchHook {
    TouchHook(void* implementation, EntityTouchPreCallback callback)
        : address(implementation), callbacks(std::make_shared<const TouchCallbacks>(1, callback)) {}

    void* address;
    polyhook::HookHandle handle{};
    bool callbackRegistered{};
    TouchCallbackSlot callbacks;
    unsigned dispatchDepth{};
    bool detachPending{};
    bool detachFailureReported{};
};

// Touch consumers can register another implementation while this record is in use.
std::vector<std::unique_ptr<TouchHook>> g_hooks;
bool g_deferredDetachReady{};
#if defined(FUNROUNDS_NATIVE_LIFECYCLE_PROBE)
bool g_probeFailNextTouchAdd = false;
bool g_probeFailNextTouchRemove = false;
const char* g_touchProbeFailure = "Touch probe did not run";
std::int32_t g_touchRetryProbeCalls = 0;
std::int32_t g_touchForeignProbeCalls = 0;

std::int32_t TouchRetryProbeCallback(std::int32_t, std::int32_t) {
    ++g_touchRetryProbeCalls;
    return 0;
}

std::int32_t TouchForeignProbeCallback(std::int32_t, std::int32_t) {
    // The foreign callback is only passed to UnhookTouch, but keep its body
    // distinct from TouchRetryProbeCallback so Release ICF cannot alias them.
    return 1;
}

polyhook::ResultType TouchForeignNativeProbe(polyhook::HookHandle,
                                             polyhook::ParametersHandle,
                                             std::int32_t,
                                             polyhook::ReturnHandle,
                                             polyhook::CallbackType type) {
    if (type == polyhook::CallbackType::Pre) {
        ++g_touchForeignProbeCalls;
    }
    return polyhook::ResultType::Ignored;
}
#endif

polyhook::ResultType TouchPre(polyhook::HookHandle hook,
                              polyhook::ParametersHandle params,
                              std::int32_t,
                              polyhook::ReturnHandle,
                              polyhook::CallbackType type) noexcept {
    if (type != polyhook::CallbackType::Pre) {
        return polyhook::ResultType::Ignored;
    }

    try {
        auto* entity = polyhook::GetArgument<void*>(params, 0);
        auto* other = polyhook::GetArgument<void*>(params, 1);
        if (!entity) {
            return polyhook::ResultType::Ignored;
        }

        const auto entityHandle = HandleFromEntity(entity);
        if (entityHandle == -1 || EntityFromHandle(entityHandle) != entity) {
            return polyhook::ResultType::Ignored;
        }
        auto otherHandle = other ? HandleFromEntity(other) : -1;
        if (otherHandle != -1 && EntityFromHandle(otherHandle) != other) {
            otherHandle = -1;
        }

        const auto it = std::find_if(g_hooks.begin(), g_hooks.end(), [hook](const auto& item) {
            return item->handle == hook;
        });
        if (it == g_hooks.end()) {
            return polyhook::ResultType::Ignored;
        }
        auto& record = **it;
        const auto callbacks = record.callbacks.load(std::memory_order_acquire);
        if (!callbacks) {
            return polyhook::ResultType::Ignored;
        }

        bool suppressOriginal = false;
        ++record.dispatchDepth;
        for (const auto callback : *callbacks) {
            try {
                suppressOriginal = callback(entityHandle, otherHandle) != 0 || suppressOriginal;
            } catch (...) {
                // One consumer cannot prevent the other Touch consumers from running.
            }
        }
        if (--record.dispatchDepth == 0 && record.detachPending) {
            record.detachPending = !record.callbacks.load(std::memory_order_acquire);
            if (record.detachPending) g_deferredDetachReady = true;
        }
        return suppressOriginal ? polyhook::ResultType::Supercede : polyhook::ResultType::Ignored;
    } catch (...) {
        return polyhook::ResultType::Ignored;
    }
}

bool RemoveHook(TouchHook& record, bool unhookIfEmpty = true) noexcept {
    try {
        if (record.dispatchDepth != 0) {
            record.detachPending = true;
            return false;
        }
        auto current = polyhook::FindDetour(record.address);
        if (!current) {
            record.handle = nullptr;
            record.callbackRegistered = false;
            return true;
        }
        if (current != record.handle) {
            return false;
        }
#if defined(FUNROUNDS_NATIVE_LIFECYCLE_PROBE)
        if (g_probeFailNextTouchRemove) {
            g_probeFailNextTouchRemove = false;
            return false;
        }
#endif

        if (record.callbacks.load(std::memory_order_acquire)) {
            return false;
        }
        if (polyhook::IsCallbackRegistered(current, polyhook::CallbackType::Pre, TouchPre)) {
            (void)polyhook::RemoveCallback(current, polyhook::CallbackType::Pre, TouchPre);
        }
        if (polyhook::IsCallbackRegistered(current, polyhook::CallbackType::Pre, TouchPre)) {
            return false;
        }
        record.callbackRegistered = false;

        // PolyHook handles are shared by all plugin consumers in the process.
        // The native provider may detach only after its callback was the last
        // callback registered on this implementation.
        if (polyhook::AreCallbacksRegistered(current)) {
            record.handle = nullptr;
            return true;
        }
        if (!unhookIfEmpty) {
            record.handle = nullptr;
            return true;
        }

        (void)polyhook::UnhookDetour(record.address);
        if (polyhook::FindDetour(record.address)) {
            return false;
        }
        record.handle = nullptr;
        return true;
    } catch (...) {
        return false;
    }
}

bool DetachAll() noexcept {
    bool detached = true;
    for (auto it = g_hooks.begin(); it != g_hooks.end();) {
        auto& record = **it;
        record.callbacks.store({}, std::memory_order_release);
        if (RemoveHook(record)) {
            it = g_hooks.erase(it);
        } else {
            detached = false;
            ++it;
        }
    }
    return detached;
}

bool HasCallback(const TouchHook& hook, EntityTouchPreCallback callback) noexcept {
    const auto callbacks = hook.callbacks.load(std::memory_order_acquire);
    return callbacks && std::find(callbacks->begin(), callbacks->end(), callback) != callbacks->end();
}

void AddCallback(TouchHook& hook, EntityTouchPreCallback callback) {
    const auto callbacks = hook.callbacks.load(std::memory_order_acquire);
    auto updated = std::make_shared<std::vector<EntityTouchPreCallback>>();
    if (callbacks) {
        *updated = *callbacks;
    }
    updated->push_back(callback);
    hook.callbacks.store(TouchCallbackSnapshot(std::move(updated)), std::memory_order_release);
}

void RemoveCallback(TouchHook& hook, EntityTouchPreCallback callback) {
    const auto callbacks = hook.callbacks.load(std::memory_order_acquire);
    if (!callbacks || std::find(callbacks->begin(), callbacks->end(), callback) == callbacks->end()) {
        return;
    }
    if (callbacks->size() == 1) {
        hook.callbacks.store({}, std::memory_order_release);
        return;
    }
    auto updated = std::make_shared<std::vector<EntityTouchPreCallback>>();
    updated->reserve(callbacks->size() - 1);
    for (const auto current : *callbacks) {
        if (current != callback) {
            updated->push_back(current);
        }
    }
    hook.callbacks.store(TouchCallbackSnapshot(std::move(updated)), std::memory_order_release);
}

bool AddTouchCallback(polyhook::HookHandle hook) {
#if defined(FUNROUNDS_NATIVE_LIFECYCLE_PROBE)
    if (g_probeFailNextTouchAdd) {
        g_probeFailNextTouchAdd = false;
        return false;
    }
#endif
    return polyhook::AddCallback(hook, polyhook::CallbackType::Pre, TouchPre);
}

bool GetTouchAddress(std::int32_t entityHandle, void*& implementation) {
    implementation = nullptr;
    if (!EnsureEngine() || entityHandle == -1) {
        return false;
    }
    void* entity = EntityFromHandle(entityHandle);
    if (!entity || HandleFromEntity(entity) != entityHandle) {
        return false;
    }

    const auto offset = ProbeOffset(OffsetKey{"CBaseEntity::Touch"});
    if (offset < 0) {
        return false;
    }
    auto** vtable = *reinterpret_cast<void***>(entity);
    if (!vtable || !vtable[offset]) {
        return false;
    }
    implementation = vtable[offset];
    return true;
}

} // namespace

bool IsTouchAvailable() {
    if (!EnsureEngine()) {
        return false;
    }
    const auto offset = ProbeOffset(OffsetKey{"CBaseEntity::Touch"});
    return offset >= 0;
}

bool HookTouch(std::int32_t entityHandle, EntityTouchPreCallback callback) {
    if (!callback || !__polyhook_HookDetour || !__polyhook_FindDetour ||
        !__polyhook_AddCallback || !__polyhook_IsCallbackRegistered ||
        !__polyhook_RemoveCallback || !__polyhook_UnhookDetour ||
        !__polyhook_AreCallbacksRegistered) {
        return false;
    }
    void* implementation = nullptr;
    if (!GetTouchAddress(entityHandle, implementation)) {
        return false;
    }

    const auto it = std::find_if(g_hooks.begin(), g_hooks.end(), [implementation](const auto& hook) {
        return hook->address == implementation;
    });
    if (it != g_hooks.end()) {
        auto& existing = *it;
        if (existing->handle != polyhook::FindDetour(implementation)) {
            return false;
        }
        const bool alreadySubscribed = HasCallback(*existing, callback);
        if (!alreadySubscribed) {
            AddCallback(*existing, callback);
        }
        if (!existing->callbackRegistered ||
            !polyhook::IsCallbackRegistered(existing->handle, polyhook::CallbackType::Pre, TouchPre)) {
            try {
                (void)AddTouchCallback(existing->handle);
                existing->callbackRegistered =
                    polyhook::IsCallbackRegistered(existing->handle, polyhook::CallbackType::Pre, TouchPre);
            } catch (...) {
                existing->callbackRegistered =
                    polyhook::IsCallbackRegistered(existing->handle, polyhook::CallbackType::Pre, TouchPre);
            }
        }
        if (existing->callbackRegistered) {
            existing->detachFailureReported = false;
        } else if (!alreadySubscribed) {
            RemoveCallback(*existing, callback);
        }
        return existing->callbackRegistered;
    }

    // Allocate the record, its initial snapshot and a registry slot before creating a detour.
    const auto borrowed = polyhook::FindDetour(implementation);
    auto owner = std::make_unique<TouchHook>(implementation, callback);
    auto& record = *owner;
    g_hooks.reserve(g_hooks.size() + 1);
    if (borrowed) {
        record.handle = borrowed;
    } else {
        constexpr std::array argumentKinds{polyhook::DataType::Pointer, polyhook::DataType::Pointer};
        const plg::vector<polyhook::DataType> argumentTypes(argumentKinds.begin(), argumentKinds.end());
        record.handle = polyhook::HookDetour(implementation, polyhook::DataType::Void, argumentTypes,
                                             -1, "FunRounds::CBaseEntity::Touch");
        if (!record.handle) return false;
    }
    g_hooks.push_back(std::move(owner));
    try {
        (void)AddTouchCallback(record.handle);
        record.callbackRegistered = polyhook::IsCallbackRegistered(record.handle, polyhook::CallbackType::Pre, TouchPre);
    } catch (...) {
        record.callbackRegistered = borrowed && polyhook::IsCallbackRegistered(borrowed, polyhook::CallbackType::Pre, TouchPre);
    }
    if (!record.callbackRegistered) {
        record.callbacks.store({}, std::memory_order_release);
        // A borrowed empty detour still belongs to its creator if registration failed.
        if (RemoveHook(record, !borrowed)) {
            g_hooks.pop_back();
        }
        return false;
    }
    return true;
}

#if defined(FUNROUNDS_NATIVE_LIFECYCLE_PROBE)
bool ProbeTouchUnhookContract(std::int32_t entityHandle) noexcept {
    g_touchProbeFailure = "an existing Touch record was present at probe start";
    if (!g_hooks.empty()) {
        return false;
    }
    void* touchAddress = nullptr;
    const auto cleanupSharedProbe = [&]() noexcept {
        if (const auto current = touchAddress ? polyhook::FindDetour(touchAddress) : nullptr) {
            if (polyhook::IsCallbackRegistered(current, polyhook::CallbackType::Pre, TouchForeignNativeProbe)) {
                (void)polyhook::RemoveCallback(current, polyhook::CallbackType::Pre, TouchForeignNativeProbe);
            }
        }
        (void)ShutdownTouch();
        if (const auto current = touchAddress ? polyhook::FindDetour(touchAddress) : nullptr;
            current && !polyhook::AreCallbacksRegistered(current)) {
            (void)polyhook::UnhookDetour(touchAddress);
        }
    };
    try {
        // Unhooking an unused callback is idempotent, while null is never a
        // valid callback identity.
        if (UnhookTouch(nullptr) || !UnhookTouch(TouchForeignProbeCallback) || !g_hooks.empty()) {
            g_touchProbeFailure = "an unused callback was not an idempotent no-op";
            return false;
        }

        g_probeFailNextTouchAdd = true;
        g_probeFailNextTouchRemove = true;
        const bool firstHook = HookTouch(entityHandle, TouchRetryProbeCallback);
        const bool retained = g_hooks.size() == 1 && !g_hooks.front()->callbacks.load(std::memory_order_acquire) &&
                              !g_hooks.front()->callbackRegistered;
        g_touchProbeFailure = "failed callback registration did not retain an empty retryable hook record";
        if (firstHook || !retained) {
            return false;
        }

        const bool retryHook = HookTouch(entityHandle, TouchRetryProbeCallback);
        const bool ready = retryHook && HasCallback(*g_hooks.front(), TouchRetryProbeCallback) &&
                           g_hooks.front()->callbackRegistered;
        g_touchProbeFailure = "the retried Touch callback did not become live";
        if (!ready) {
            return false;
        }

        const bool secondHook = HookTouch(entityHandle, TouchForeignProbeCallback);
        const bool shared = secondHook && HasCallback(*g_hooks.front(), TouchRetryProbeCallback) &&
                            HasCallback(*g_hooks.front(), TouchForeignProbeCallback) &&
                            g_hooks.front()->callbackRegistered;
        g_touchProbeFailure = "two Touch callbacks did not share one live detour";
        if (!shared) {
            return false;
        }

        // A different callback may unhook its own empty lease, but must not
        // disturb the callback that owns the live Touch detours.
        const bool retryOwnerRemoved = UnhookTouch(TouchRetryProbeCallback);
        const bool foreignOwnerPreserved = g_hooks.size() == 1 &&
                                    !HasCallback(*g_hooks.front(), TouchRetryProbeCallback) &&
                                    HasCallback(*g_hooks.front(), TouchForeignProbeCallback) &&
                                    g_hooks.front()->callbackRegistered &&
                                    polyhook::IsCallbackRegistered(g_hooks.front()->handle,
                                                                   polyhook::CallbackType::Pre,
                                                                   TouchPre);
        const bool retryNoOp = UnhookTouch(TouchRetryProbeCallback);
        const bool foreignStillLive = g_hooks.size() == 1 &&
                                      HasCallback(*g_hooks.front(), TouchForeignProbeCallback) &&
                                      g_hooks.front()->callbackRegistered;
        g_touchProbeFailure = "removing one consumer disturbed the other Touch callback";
        if (!retryOwnerRemoved || !foreignOwnerPreserved || !retryNoOp || !foreignStillLive) {
            return false;
        }

        // Keep a failed owner detach recorded and retryable. A no-owner call in
        // between must not erase or detach that retained owner state.
        g_probeFailNextTouchRemove = true;
        const bool firstDetach = UnhookTouch(TouchForeignProbeCallback);
        const bool retainedAfterDetachFailure = !firstDetach && g_hooks.size() == 1 &&
                                                !g_hooks.front()->callbacks.load(std::memory_order_acquire) &&
                                                g_hooks.front()->callbackRegistered &&
                                                polyhook::IsCallbackRegistered(g_hooks.front()->handle,
                                                                               polyhook::CallbackType::Pre,
                                                                               TouchPre);
        const bool foreignNoOpOnRetainedOwner = UnhookTouch(TouchForeignProbeCallback);
        const bool unhooked = UnhookTouch(TouchForeignProbeCallback);
        g_probeFailNextTouchAdd = false;
        g_probeFailNextTouchRemove = false;
        g_touchProbeFailure = "final Touch detach did not remain retryable after a failed attempt";
        if (!retainedAfterDetachFailure || !foreignNoOpOnRetainedOwner || !unhooked || !g_hooks.empty()) {
            return false;
        }
        g_touchProbeFailure = "failed attachment destroyed a borrowed empty detour";
        if (!GetTouchAddress(entityHandle, touchAddress)) {
            return false;
        }
        const plg::vector<polyhook::DataType> arguments{polyhook::DataType::Pointer, polyhook::DataType::Pointer};
        const auto emptyBorrowed = polyhook::HookDetour(touchAddress, polyhook::DataType::Void,
                                                       arguments, -1, "Fixture::EmptyBorrowedTouch");
        g_probeFailNextTouchAdd = true;
        const bool failedBorrowPreserved = emptyBorrowed && !HookTouch(entityHandle, TouchRetryProbeCallback) &&
            g_hooks.empty() && polyhook::FindDetour(touchAddress) == emptyBorrowed &&
            !polyhook::AreCallbacksRegistered(emptyBorrowed);
        g_probeFailNextTouchAdd = false;
        if (!failedBorrowPreserved || !HookTouch(entityHandle, TouchRetryProbeCallback) ||
            !UnhookTouch(TouchRetryProbeCallback) || polyhook::FindDetour(touchAddress)) {
            cleanupSharedProbe();
            return false;
        }

        g_touchProbeFailure = "cross-plugin Touch detach or reattachment failed";
        if (!HookTouch(entityHandle, TouchRetryProbeCallback)) {
            cleanupSharedProbe();
            return false;
        }
        const auto hook = g_hooks.front()->handle;
        if (!polyhook::AddCallback(hook, polyhook::CallbackType::Pre, TouchForeignNativeProbe)) {
            cleanupSharedProbe();
            return false;
        }
        g_touchRetryProbeCalls = 0;
        g_touchForeignProbeCalls = 0;
        s2sdk::NativeFixtureFireTouch();
        const bool bothRan = g_touchRetryProbeCalls == 1 && g_touchForeignProbeCalls == 1;
        const bool detached = UnhookTouch(TouchRetryProbeCallback) && g_hooks.empty() &&
            polyhook::FindDetour(touchAddress) == hook &&
            polyhook::IsCallbackRegistered(hook, polyhook::CallbackType::Pre, TouchForeignNativeProbe) &&
            !polyhook::IsCallbackRegistered(hook, polyhook::CallbackType::Pre, TouchPre);
        s2sdk::NativeFixtureFireTouch();
        const bool foreignSurvived = g_touchRetryProbeCalls == 1 && g_touchForeignProbeCalls == 2;
        const bool reattached = HookTouch(entityHandle, TouchRetryProbeCallback) &&
            polyhook::FindDetour(touchAddress) == hook;
        s2sdk::NativeFixtureFireTouch();
        const bool bothRanAgain = g_touchRetryProbeCalls == 2 && g_touchForeignProbeCalls == 3;
        const bool foreignRemoved = polyhook::RemoveCallback(hook, polyhook::CallbackType::Pre, TouchForeignNativeProbe);
        s2sdk::NativeFixtureFireTouch();
        const bool ownSurvived = g_touchRetryProbeCalls == 3 && g_touchForeignProbeCalls == 3;
        const bool released = UnhookTouch(TouchRetryProbeCallback) && g_hooks.empty() &&
            polyhook::FindDetour(touchAddress) == nullptr;
        if (!bothRan || !detached || !foreignSurvived || !reattached || !bothRanAgain ||
            !foreignRemoved || !ownSurvived || !released) {
            cleanupSharedProbe();
            return false;
        }
        g_touchProbeFailure = "";
        return true;
    } catch (...) {
        g_probeFailNextTouchAdd = false;
        g_probeFailNextTouchRemove = false;
        g_touchProbeFailure = "Touch callback probe threw";
        cleanupSharedProbe();
        return false;
    }
}

const char* TouchUnhookProbeFailure() noexcept {
    return g_touchProbeFailure;
}
#endif

bool UnhookTouch(EntityTouchPreCallback callback) {
    if (!callback) {
        return false;
    }
    bool detached = true;
    for (auto it = g_hooks.begin(); it != g_hooks.end();) {
        auto& record = **it;
        RemoveCallback(record, callback);
        if (record.callbacks.load(std::memory_order_acquire)) {
            ++it;
            continue;
        }
        if (record.dispatchDepth || record.detachPending) {
            record.detachPending = true;
            ++it;
            continue;
        }
        if (RemoveHook(record)) {
            it = g_hooks.erase(it);
        } else {
            detached = false;
            ++it;
        }
    }
    return detached;
}

void FlushDeferredTouchDetaches() noexcept {
    // Even the last TouchPre returns into PolyHook, which can still call the original.
    // Only the subsequent plugin update may destroy that detour.
    if (!std::exchange(g_deferredDetachReady, false)) return;
    for (auto it = g_hooks.begin(); it != g_hooks.end();) {
        auto& record = **it;
        if (record.detachPending && !record.dispatchDepth) {
            if (record.callbacks.load(std::memory_order_acquire)) {
                record.detachPending = false;
            } else if (RemoveHook(record)) {
                it = g_hooks.erase(it);
                continue;
            } else {
                g_deferredDetachReady = true;
                if (!std::exchange(record.detachFailureReported, true)) {
                    char message[128];
                    std::snprintf(message, sizeof(message), "Deferred Touch detach failed for hook %p; retained for retry", record.handle);
                    plg::Log(message, plg::Severity::Warning, plg::source_location::current());
                }
            }
        }
        ++it;
    }
}

bool ShutdownTouch() noexcept {
    return DetachAll();
}

} // namespace funrounds::native::detail

extern "C" PLUGIN_API bool IsEntityTouchPreHookAvailable() {
    try {
        return funrounds::native::detail::IsTouchAvailable();
    } catch (...) {
        return false;
    }
}

extern "C" PLUGIN_API bool HookEntityTouchPre(std::int32_t entityHandle,
                                               funrounds::native::detail::EntityTouchPreCallback callback) {
    try {
        return funrounds::native::detail::HookTouch(entityHandle, callback);
    } catch (...) {
        return false;
    }
}

extern "C" PLUGIN_API bool UnhookEntityTouchPre(
    funrounds::native::detail::EntityTouchPreCallback callback) {
    try {
        return funrounds::native::detail::UnhookTouch(callback);
    } catch (...) {
        return false;
    }
}
