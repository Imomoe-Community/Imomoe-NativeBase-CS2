// Copyright (C) 2026 Mai Ooizumi
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "suicide.hpp"

#include <array>
#include <atomic>
#include <cstdint>
#include <cstring>

#include <entity2/entityidentity.h>
#include <entity2/entitynetwork.h>
#include <polyhook/polyhook.hpp>
#include <plugin_export.h>
#include <s2sdk/s2sdk.hpp>

#include "detour_slot.hpp"
#include "engine.hpp"

namespace funrounds::native::detail {
namespace {

// AcquireMethod::PickUp and AcquireResult::NotAllowedByProhibition in CS2 CCSPlayer_ItemServices::CanAcquire.
constexpr std::int32_t kAcquireMethodPickUp = 0;
constexpr std::int8_t kAcquireResultNotAllowedByProhibition = 8;
constexpr auto kCanAcquireSignature = SignatureKey{"CCSPlayer_ItemServices::CanAcquire"};
constexpr char kCanAcquireHookName[] = "FunRounds::CCSPlayer_ItemServices::CanAcquire";
constexpr std::uint64_t kLookAtWeaponButton = std::uint64_t{1} << 35;
constexpr std::uint8_t kLifeAlive = 0;

struct InspectSchema {
    SchemaField movementServices{};
    SchemaField movementButtons{};
    SchemaField buttonStates{};
    SchemaField lifeState{};
    SchemaField itemServicesChain{};
    SchemaField pawnController{};
    bool ready{};
};

struct ItemAcquireSchema {
    std::size_t econItemOffset{};
    bool ready{};
};

InspectSchema g_schema;
ItemAcquireSchema g_itemSchema;

struct HookState {
    void* address{};
    polyhook::HookHandle handle{};
    PlayerCanAcquireCallback owner{};
    PlayerCanAcquireCallback callback{};
    PlayerCanAcquireItemCallback itemOwner{};
    PlayerCanAcquireItemCallback itemCallback{};
};

HookState g_hook;
std::atomic<unsigned> g_dispatchDepth{};
bool g_detachPending{};
std::atomic<bool> g_deferredDetachReady{};

polyhook::ResultType CanAcquirePre(polyhook::HookHandle,
                                   polyhook::ParametersHandle,
                                   std::int32_t,
                                   polyhook::ReturnHandle,
                                   polyhook::CallbackType) noexcept;

void* CanAcquireAddress() noexcept {
    if (!EnsureEngine() || !__s2sdk_GetGameConfigSignature) {
        return nullptr;
    }
    return ProbeSignature(kCanAcquireSignature);
}

bool HasInspectSchema() noexcept {
    if (g_schema.ready) {
        return true;
    }
    if (!EnsureEngine() ||
        !ResolveSchemaField("CBasePlayerPawn", "m_pMovementServices", sizeof(void*), g_schema.movementServices) ||
        !ResolveSchemaField("CPlayer_MovementServices", "m_nButtons", 0, g_schema.movementButtons) ||
        !ResolveSchemaField("CInButtonState", "m_pButtonStates", sizeof(std::uint64_t[3]), g_schema.buttonStates) ||
        !ResolveSchemaField("CBaseEntity", "m_lifeState", sizeof(std::uint8_t), g_schema.lifeState) ||
        !ResolvePlayerPawnComponentChain(g_schema.itemServicesChain) ||
        !ResolveSchemaField("CBasePlayerPawn", "m_hController", sizeof(std::uint32_t), g_schema.pawnController)) {
        return false;
    }
    const auto buttonsEnd = static_cast<std::size_t>(g_schema.buttonStates.offset) + g_schema.buttonStates.size;
    if (g_schema.movementButtons.offset < 0 || g_schema.buttonStates.offset < 0 ||
        buttonsEnd > g_schema.movementButtons.size || g_schema.movementServices.offset < 0 ||
        g_schema.lifeState.offset < 0 || g_schema.itemServicesChain.offset < 0 ||
        g_schema.pawnController.offset < 0) {
        g_schema = {};
        return false;
    }
    g_schema.ready = true;
    return true;
}

bool HasItemAcquireSchema() noexcept {
    if (g_itemSchema.ready) {
        return true;
    }
    SchemaField attributeManager{};
    SchemaField econItem{};
    if (!EnsureEngine() ||
        !ResolveSchemaField("CEconEntity", "m_AttributeManager", 0, attributeManager) ||
        !ResolveSchemaField("CAttributeContainer", "m_Item", 0, econItem)) {
        return false;
    }
    if (attributeManager.offset < 0 || econItem.offset < 0 || econItem.size == 0 ||
        static_cast<std::size_t>(econItem.offset) + econItem.size > attributeManager.size) {
        g_itemSchema = {};
        return false;
    }
    g_itemSchema.econItemOffset =
        static_cast<std::size_t>(attributeManager.offset) + static_cast<std::size_t>(econItem.offset);
    g_itemSchema.ready = true;
    return true;
}

template <typename T>
T ReadField(const void* object, const SchemaField& field) noexcept {
    T value{};
    if (object && field.offset >= 0 && field.size >= sizeof(T)) {
        std::memcpy(&value, static_cast<const std::byte*>(object) + field.offset, sizeof(T));
    }
    return value;
}

void* MovementServices(void* pawn) noexcept {
    return ReadField<void*>(pawn, g_schema.movementServices);
}

std::uint8_t LifeState(void* pawn) noexcept {
    return ReadField<std::uint8_t>(pawn, g_schema.lifeState);
}

std::int32_t PawnForItemServices(void* services) noexcept {
    if (!services || g_schema.itemServicesChain.offset < 0 ||
        g_schema.itemServicesChain.size < sizeof(CNetworkVarChainer)) {
        return -1;
    }
    auto* chain = reinterpret_cast<CNetworkVarChainer*>(
        static_cast<std::byte*>(services) + g_schema.itemServicesChain.offset);
    auto* pawn = chain->GetObject();
    const auto handle = HandleFromEntity(pawn);
    return pawn && IsPlayerPawn(handle) && HandleFromEntity(pawn) == handle ? handle : -1;
}

bool RemoveHook(bool unhookIfEmpty = true, bool allowDefer = false) noexcept {
    g_hook.callback = nullptr;
    g_hook.itemCallback = nullptr;
    if (g_dispatchDepth.load(std::memory_order_acquire) != 0) {
        g_detachPending = true;
        g_deferredDetachReady.store(true, std::memory_order_release);
        return allowDefer;
    }
    if (!g_hook.address) {
        g_hook = {};
        g_detachPending = false;
        return true;
    }
    try {
        const auto current = polyhook::FindDetour(g_hook.address);
        if (!current) {
            g_hook = {};
            g_detachPending = false;
            return true;
        }
        if (current != g_hook.handle) {
            return false;
        }
        if (polyhook::IsCallbackRegistered(current, polyhook::CallbackType::Pre, CanAcquirePre)) {
            (void)polyhook::RemoveCallback(current, polyhook::CallbackType::Pre, CanAcquirePre);
        }
        if (polyhook::IsCallbackRegistered(current, polyhook::CallbackType::Pre, CanAcquirePre)) {
            return false;
        }
        if (polyhook::AreCallbacksRegistered(current)) {
            g_hook = {};
            g_detachPending = false;
            return true;
        }
        if (!unhookIfEmpty) {
            g_hook = {};
            g_detachPending = false;
            return true;
        }
        (void)polyhook::UnhookDetour(g_hook.address);
        if (polyhook::FindDetour(g_hook.address)) {
            return false;
        }
        g_hook = {};
        g_detachPending = false;
        return true;
    } catch (...) {
        return false;
    }
}

std::int32_t ResolveAcquiredItemHandle(void* econItemView) noexcept {
    if (!econItemView || !g_itemSchema.ready) {
        return -1;
    }
    const auto viewAddr = reinterpret_cast<std::uintptr_t>(econItemView);
    if (viewAddr < g_itemSchema.econItemOffset) {
        return -1;
    }
    auto* const candidate = reinterpret_cast<void*>(viewAddr - g_itemSchema.econItemOffset);
    // EntPointerToEntHandle validates pointer identity via CGameEntitySystem::IsEntityPtr
    // without dereferencing non-entity addresses.
    const auto itemHandle = HandleFromEntity(candidate);
    return itemHandle != -1 && EntityFromHandle(itemHandle) == candidate ? itemHandle : -1;
}

polyhook::ResultType CanAcquirePre(polyhook::HookHandle,
                                   polyhook::ParametersHandle params,
                                   std::int32_t,
                                   polyhook::ReturnHandle ret,
                                   polyhook::CallbackType type) noexcept {
    DispatchDepthGuard guard(g_dispatchDepth);
    if (type != polyhook::CallbackType::Pre || (!g_hook.callback && !g_hook.itemCallback)) {
        return polyhook::ResultType::Ignored;
    }
    try {
        auto* services = polyhook::GetArgument<void*>(params, 0);
        const auto method = polyhook::GetArgument<std::int32_t>(params, 2);
        if (method != kAcquireMethodPickUp || !services) {
            return polyhook::ResultType::Ignored;
        }
        const auto pawnHandle = PawnForItemServices(services);
        void* pawn = EntityFromHandle(pawnHandle);
        if (pawnHandle == -1 || !pawn || LifeState(pawn) != kLifeAlive) {
            return polyhook::ResultType::Ignored;
        }
        const auto controllerHandle = static_cast<std::int32_t>(ReadField<std::uint32_t>(pawn, g_schema.pawnController));
        auto* controller = EntityFromHandle(controllerHandle);
        if (controllerHandle == -1 || HandleFromEntity(pawn) != pawnHandle ||
            !IsPlayerController(controllerHandle) || !controller ||
            HandleFromEntity(controller) != controllerHandle) {
            return polyhook::ResultType::Ignored;
        }
        if (g_hook.callback && g_hook.callback(pawnHandle, controllerHandle) != 0) {
            polyhook::SetReturn<std::int8_t>(ret, kAcquireResultNotAllowedByProhibition);
            return polyhook::ResultType::Supercede;
        }
        if (g_hook.itemCallback) {
            auto* const econItemView = polyhook::GetArgument<void*>(params, 1);
            const auto itemHandle = ResolveAcquiredItemHandle(econItemView);
            if (g_hook.itemCallback(pawnHandle, controllerHandle, itemHandle) != 0) {
                polyhook::SetReturn<std::int8_t>(ret, kAcquireResultNotAllowedByProhibition);
                return polyhook::ResultType::Supercede;
            }
        }
        return polyhook::ResultType::Ignored;
    } catch (...) {
        return polyhook::ResultType::Ignored;
    }
}

} // namespace

bool HasSuicideSupport() {
    const auto address = CanAcquireAddress();
    const bool inspectSchemaReady = HasInspectSchema();
    const bool polyhookReady = __polyhook_HookDetour && __polyhook_FindDetour && __polyhook_AddCallback &&
                               __polyhook_IsCallbackRegistered && __polyhook_AreCallbacksRegistered &&
                               __polyhook_RemoveCallback &&
                               __polyhook_UnhookDetour;
    return address && inspectSchemaReady && polyhookReady;
}

bool HasPlayerCanAcquireItemSupport() {
    return HasSuicideSupport() && HasItemAcquireSchema();
}

std::int32_t LookAtWeaponButtonState(std::int32_t pawnHandle) {
    if (pawnHandle == -1 || !HasInspectSchema() || !s2sdk::IsEntityPlayerPawn(pawnHandle)) {
        return -1;
    }
    void* pawn = EntityFromHandle(pawnHandle);
    if (!pawn || HandleFromEntity(pawn) != pawnHandle || LifeState(pawn) != kLifeAlive) {
        return -1;
    }
    void* movement = MovementServices(pawn);
    if (!movement) {
        return -1;
    }
    const auto states = ReadField<std::array<std::uint64_t, 3>>(
        static_cast<std::byte*>(movement) + g_schema.movementButtons.offset, g_schema.buttonStates);
    return ((states[0] | states[2]) & kLookAtWeaponButton) != 0 ? 1 : 0;
}

bool EnsureCanAcquireDetour(void* address) {
    if (!address) {
        return false;
    }
    if (g_hook.address && g_hook.address != address) {
        return false;
    }
    if (g_hook.address) {
        const auto current = polyhook::FindDetour(address);
        if (!current || current != g_hook.handle) {
            if (g_hook.owner || g_hook.itemOwner) {
                return false;
            }
            // This address has a known typed ABI, so a replacement detour at
            // the same entry point can be joined through its current handle.
            g_hook.address = nullptr;
            g_hook.handle = nullptr;
        } else {
            try {
                if (!polyhook::IsCallbackRegistered(g_hook.handle, polyhook::CallbackType::Pre, CanAcquirePre)) {
                    (void)polyhook::AddCallback(g_hook.handle, polyhook::CallbackType::Pre, CanAcquirePre);
                }
                const bool ok = polyhook::IsCallbackRegistered(g_hook.handle, polyhook::CallbackType::Pre, CanAcquirePre);
                if (ok) g_detachPending = false;
                return ok;
            } catch (...) {
                return false;
            }
        }
    }
    constexpr std::array argumentKinds{polyhook::DataType::Pointer,
                                       polyhook::DataType::Pointer,
                                       polyhook::DataType::Int32,
                                       polyhook::DataType::Pointer};
    const plg::vector<polyhook::DataType> argumentTypes(argumentKinds.begin(), argumentKinds.end());
    auto hook = polyhook::FindDetour(address);
    const bool createdDetour = hook == nullptr;
    if (!hook) {
        hook = polyhook::HookDetour(address, polyhook::DataType::Int8,
                                    argumentTypes, -1,
                                    kCanAcquireHookName);
    }
    if (!hook) {
        return false;
    }
    g_hook.address = address;
    g_hook.handle = hook;
    try {
        (void)polyhook::AddCallback(hook, polyhook::CallbackType::Pre, CanAcquirePre);
        if (!polyhook::IsCallbackRegistered(hook, polyhook::CallbackType::Pre, CanAcquirePre)) {
            (void)RemoveHook(createdDetour, false);
            return false;
        }
        g_detachPending = false;
        return true;
    } catch (...) {
        (void)RemoveHook(createdDetour, false);
        return false;
    }
}

bool HookPlayerCanAcquire(PlayerCanAcquireCallback callback) {
    if (!callback || !HasSuicideSupport()) {
        return false;
    }
    if (g_hook.owner && g_hook.owner != callback) {
        return false;
    }
    if (!EnsureCanAcquireDetour(CanAcquireAddress())) {
        return false;
    }
    g_hook.owner = callback;
    g_hook.callback = callback;
    return true;
}

bool UnhookPlayerCanAcquire(PlayerCanAcquireCallback callback) {
    if (!callback || callback != g_hook.owner) {
        return false;
    }
    g_hook.owner = nullptr;
    g_hook.callback = nullptr;
    if (g_hook.itemOwner || g_hook.itemCallback) {
        return true;
    }
    return RemoveHook(true, true);
}

bool HookPlayerCanAcquireItem(PlayerCanAcquireItemCallback callback) {
    if (!callback || !HasPlayerCanAcquireItemSupport()) {
        return false;
    }
    if (g_hook.itemOwner && g_hook.itemOwner != callback) {
        return false;
    }
    if (!EnsureCanAcquireDetour(CanAcquireAddress())) {
        return false;
    }
    g_hook.itemOwner = callback;
    g_hook.itemCallback = callback;
    return true;
}

bool UnhookPlayerCanAcquireItem(PlayerCanAcquireItemCallback callback) {
    if (!callback || callback != g_hook.itemOwner) {
        return false;
    }
    g_hook.itemOwner = nullptr;
    g_hook.itemCallback = nullptr;
    if (g_hook.owner || g_hook.callback) {
        return true;
    }
    return RemoveHook(true, true);
}

bool ShutdownSuicide() noexcept {
    g_hook.owner = nullptr;
    g_hook.itemOwner = nullptr;
    if (!RemoveHook(true, false)) {
        return false;
    }
    g_schema = {};
    g_itemSchema = {};
    return true;
}

void FlushDeferredSuicideDetaches() noexcept {
    if (!g_deferredDetachReady.exchange(false, std::memory_order_acq_rel)) return;
    if (!g_detachPending) return;
    if (g_hook.owner || g_hook.itemOwner || g_hook.callback || g_hook.itemCallback) {
        g_detachPending = false;
        return;
    }
    if (!RemoveHook(true, false)) {
        g_deferredDetachReady.store(true, std::memory_order_release);
    }
}

} // namespace funrounds::native::detail

extern "C" PLUGIN_API bool HasSuicideSupport() {
    try {
        return funrounds::native::detail::HasSuicideSupport();
    } catch (...) {
        return false;
    }
}

extern "C" PLUGIN_API bool HasPlayerCanAcquireItemSupport() {
    try {
        return funrounds::native::detail::HasPlayerCanAcquireItemSupport();
    } catch (...) {
        return false;
    }
}

extern "C" PLUGIN_API std::int32_t GetLookAtWeaponButtonState(std::int32_t pawnHandle) {
    try {
        return funrounds::native::detail::LookAtWeaponButtonState(pawnHandle);
    } catch (...) {
        return -1;
    }
}

extern "C" PLUGIN_API bool HookPlayerCanAcquire(
    funrounds::native::detail::PlayerCanAcquireCallback callback) {
    try {
        return funrounds::native::detail::HookPlayerCanAcquire(callback);
    } catch (...) {
        return false;
    }
}

extern "C" PLUGIN_API bool UnhookPlayerCanAcquire(
    funrounds::native::detail::PlayerCanAcquireCallback callback) {
    try {
        return funrounds::native::detail::UnhookPlayerCanAcquire(callback);
    } catch (...) {
        return false;
    }
}

extern "C" PLUGIN_API bool HookPlayerCanAcquireItem(
    funrounds::native::detail::PlayerCanAcquireItemCallback callback) {
    try {
        return funrounds::native::detail::HookPlayerCanAcquireItem(callback);
    } catch (...) {
        return false;
    }
}

extern "C" PLUGIN_API bool UnhookPlayerCanAcquireItem(
    funrounds::native::detail::PlayerCanAcquireItemCallback callback) {
    try {
        return funrounds::native::detail::UnhookPlayerCanAcquireItem(callback);
    } catch (...) {
        return false;
    }
}
