// Copyright (C) 2026 Mai Ooizumi
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "player_movement_policy.hpp"

#include <array>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <optional>
#include <thread>

#include <entity2/entityinstance.h>
#include <entity2/entitynetwork.h>
#include <plugin_export.h>
#include <polyhook/polyhook.hpp>
#include <s2sdk/s2sdk.hpp>
#include <tier0/convar.h>

#include "detour_slot.hpp"
#include "engine.hpp"
#include "entity_handle.hpp"
#include "player_convar_policy.hpp"

namespace funrounds::native::detail {
namespace {

using Eligibility = bool (*)(std::int32_t, std::int32_t, std::int32_t);
using NoSpreadQuery = std::int32_t (*)(std::int32_t, std::int32_t, std::int32_t);
using MovementConVarQuery = std::uint32_t (*)(
    std::int32_t, std::int32_t, std::int32_t,
    bool&, bool&, float&, float&, float&, float&, float&);
using Phase = polyhook::CallbackType;
using Result = polyhook::ResultType;

constexpr std::size_t kMovementConVarCount = 8;

struct Hook {
    void* entry{};
    void* address{};
    polyhook::HookHandle handle{};
    PairedDispatchTracker dispatch{};
    bool detachPending{};

    void Reset() noexcept {
        entry = nullptr;
        address = nullptr;
        handle = nullptr;
        detachPending = false;
    }
};

struct State {
    Hook permission{}, movement{}, legacyJump{}, modernJump{}, weaponNoSpread{}, movementConVars{};
    SchemaField freeze{}, movementOwner{}, controller{}, ownerEntity{}, legacyContext{}, modernContext{};
    ConVarData** jumpRef{};
    ConVarData** noSpreadRef{};
    std::array<ConVarData**, kMovementConVarCount> movementConVarRefs{};
    Eligibility freezeEligible{}, jumpEligible{};
    NoSpreadQuery noSpreadQuery{};
    MovementConVarQuery movementConVarQuery{};
    std::thread::id gameThread{};

    void Reset() noexcept {
        permission.Reset();
        movement.Reset();
        legacyJump.Reset();
        modernJump.Reset();
        weaponNoSpread.Reset();
        movementConVars.Reset();
        freeze = {};
        movementOwner = {};
        controller = {};
        ownerEntity = {};
        legacyContext = {};
        modernContext = {};
        jumpRef = nullptr;
        noSpreadRef = nullptr;
        movementConVarRefs = {};
        freezeEligible = nullptr;
        jumpEligible = nullptr;
        noSpreadQuery = nullptr;
        movementConVarQuery = nullptr;
        gameThread = {};
    }
} g_state;

thread_local unsigned g_permissionLocalInFlight{};
thread_local unsigned g_movementLocalInFlight{};
thread_local unsigned g_legacyLocalInFlight{};
thread_local unsigned g_modernLocalInFlight{};
thread_local unsigned g_noSpreadLocalInFlight{};
thread_local unsigned g_movementConVarsLocalInFlight{};
std::atomic<bool> g_deferredDetachReady{};

struct FreezeRead {
    std::byte* rules{};
    unsigned nested{};
    std::uint8_t before{}, written{};
};

// The original movement and permission functions continue to apply native
// restrictions such as planting. Change only their view of the freeze flag.
thread_local FreezeRead g_permission;
thread_local FreezeRead g_movement;

bool ResolveActor() {
    if (g_state.movementOwner.size) return true;
    return __polyhook_HookDetour && __polyhook_FindDetour && __polyhook_UnhookDetour &&
        __polyhook_AddCallback && __polyhook_RemoveCallback && __polyhook_IsCallbackRegistered &&
        __polyhook_AreCallbacksRegistered && __polyhook_GetArgumentPointer &&
        __s2sdk_GetMaxClients && __s2sdk_IsClientInGame && __s2sdk_PlayerSlotToEntHandle && __s2sdk_GetClientPawn &&
        EnsureEngine() && ResolveSchemaField("CBasePlayerPawn", "m_hController", sizeof(std::uint32_t), g_state.controller) &&
        ResolvePlayerPawnComponentChain(g_state.movementOwner);
}

bool ResolveFreeze() {
    if (g_state.permission.entry && g_state.movement.entry) return true;
    if (!ResolveActor() || !__s2sdk_GetGameRules ||
        !ResolveSchemaField("CCSGameRules", "m_bFreezePeriod", sizeof(std::uint8_t), g_state.freeze)) return false;
    g_state.permission.entry = ProbeSignature(SignatureKey{"FunRounds::PlayerFreezePermission"});
    g_state.movement.entry = ProbeSignature(SignatureKey{"FunRounds::PlayerFreezeProcessMovement"});
    return g_state.permission.entry && g_state.movement.entry;
}

std::byte* MovementPawn(std::byte* services) {
    if (!services) return nullptr;
    auto* chain = reinterpret_cast<CNetworkVarChainer*>(services + g_state.movementOwner.offset);
    return reinterpret_cast<std::byte*>(chain->GetObject());
}

bool Eligible(std::byte* pawn, Eligibility eligible) {
    std::int32_t slot{}, pawnHandle{}, controllerHandle{};
    return eligible && ResolvePlayerIdentity(pawn, g_state.controller, slot, pawnHandle, controllerHandle) &&
           eligible(slot, pawnHandle, controllerHandle);
}

template <bool Movement>
Result FreezeGate(polyhook::HookHandle, polyhook::ParametersHandle params, std::int32_t,
                  polyhook::ReturnHandle, Phase phase) noexcept {
    auto& hook = Movement ? g_state.movement : g_state.permission;
    auto& localInFlight = Movement ? g_movementLocalInFlight : g_permissionLocalInFlight;
    DispatchDepthGuard guard(hook.dispatch.callbackDepth);
    struct PostLeave {
        PairedDispatchTracker& tracker;
        unsigned& local;
        bool active{};
        ~PostLeave() {
            if (active) tracker.LeavePost(local);
        }
    } postLeave{hook.dispatch, localInFlight, phase == Phase::Post};
    if (phase == Phase::Pre) {
        hook.dispatch.EnterPre(localInFlight);
    }
    if (std::this_thread::get_id() != g_state.gameThread) return Result::Ignored;
    auto& scope = Movement ? g_movement : g_permission;
    const auto& other = Movement ? g_permission : g_movement;
    if (phase == Phase::Post) {
        if (scope.nested) {
            --scope.nested;
        } else if (scope.rules) {
            if (s2sdk::GetGameRules() == scope.rules) {
                auto& freeze = reinterpret_cast<std::uint8_t*>(scope.rules)[g_state.freeze.offset];
                if (freeze == scope.written) freeze = scope.before;
            }
            scope = {};
        }
        return Result::Ignored;
    }
    if (scope.rules) {
        ++scope.nested;
        return Result::Ignored;
    }
    try {
        if (!params || !g_state.freezeEligible) return Result::Ignored;
        auto* rules = static_cast<std::byte*>(s2sdk::GetGameRules());
        if (!rules) return Result::Ignored;
        auto& freeze = reinterpret_cast<std::uint8_t*>(rules)[g_state.freeze.offset];
        if (freeze != 1 && other.rules != rules) return Result::Ignored;

        auto* pawn = static_cast<std::byte*>(polyhook::GetArgument<void*>(params, 0));
        if constexpr (Movement) pawn = MovementPawn(pawn);
        const auto effective = static_cast<std::uint8_t>(Eligible(pawn, g_state.freezeEligible) ? 0 : 1);
        if (effective != freeze) {
            scope = {rules, 0, freeze, effective};
            freeze = effective;
        }
    } catch (...) {
        // Do not take ownership if identity or the consumer cannot be resolved.
    }
    return Result::Ignored;
}

template <bool Movement>
bool Remove(Hook& hook) {
    DetourSlot slot(hook.address, hook.handle);
    return slot.Remove(Phase::Pre, FreezeGate<Movement>) &&
        slot.Remove(Phase::Post, FreezeGate<Movement>) && slot.Release();
}

bool DetachFreeze(bool allowDefer = false) {
    g_state.freezeEligible = nullptr;
    if (g_permission.rules || g_movement.rules ||
        g_state.permission.dispatch.IsBusy() || g_state.movement.dispatch.IsBusy() ||
        g_state.movementConVars.dispatch.IsBusy()) {
        g_state.permission.detachPending = true;
        g_state.movement.detachPending = true;
        g_deferredDetachReady.store(true, std::memory_order_release);
        return allowDefer;
    }
    const bool movement = Remove<true>(g_state.movement);
    const bool permission = Remove<false>(g_state.permission);
    if (movement) g_state.movement.detachPending = false;
    if (permission) g_state.permission.detachPending = false;
    return permission && movement;
}

template <bool Movement>
bool Install(Hook& hook) {
    using T = polyhook::DataType;
    DetourSlot slot(hook.address, hook.handle);
    const auto create = [&] {
        if constexpr (Movement) {
            return polyhook::HookDetour(hook.entry, T::Void, {T::Pointer, T::Pointer}, -1, "FunRounds::PlayerFreezeProcessMovement");
        } else {
            return polyhook::HookDetour(hook.entry, T::Bool, {T::Pointer}, -1, "FunRounds::PlayerFreezePermission");
        }
    };
    return slot.Acquire(hook.entry, create, Movement) && slot.Add(Phase::Post, FreezeGate<Movement>) && slot.Add(Phase::Pre, FreezeGate<Movement>);
}

bool SetFreeze(bool active, Eligibility eligibility) {
    if (!active) return (!g_state.freezeEligible || g_state.freezeEligible == eligibility) && DetachFreeze(true);
    if (!eligibility || !ResolveFreeze()) return false;
    if (g_state.freezeEligible) return g_state.freezeEligible == eligibility;
    g_state.gameThread = std::this_thread::get_id();
    if (!Install<false>(g_state.permission) || !Install<true>(g_state.movement)) {
        (void)DetachFreeze(false);
        return false;
    }
    g_state.permission.detachPending = false;
    g_state.movement.detachPending = false;
    g_state.freezeEligible = eligibility;
    return true;
}

// The engine's two jump implementations read this private ConVarData reference.
// Supply a read-only view during the selected pawn's native jump evaluation;
// neither the registered ConVar value nor its replication/callbacks are changed.
constexpr auto kJumpRef = SignatureKey{"FunRounds::PlayerAutoJumpConVarLoad"};
constexpr auto kLegacyJump = SignatureKey{"FunRounds::PlayerAutoJumpLegacy"};
constexpr auto kModernJump = SignatureKey{"FunRounds::PlayerAutoJumpModern"};

struct JumpRead {
    alignas(ConVarData) std::array<std::byte, sizeof(ConVarData)> view{};
    ConVarData* original{};
    ConVarData* written{};
    unsigned nested{};
};
thread_local JumpRead g_legacy, g_modern;

bool ResolveJump() {
    if (g_state.jumpRef) return true;
    if (!ResolveActor() ||
        !ResolveSchemaField("CCSPlayer_MovementServices", "m_LegacyJump", 0, g_state.legacyContext) ||
        !ResolveSchemaField("CCSPlayer_MovementServices", "m_ModernJump", 0, g_state.modernContext)) return false;
    g_state.legacyJump.entry = ProbeSignature(kLegacyJump);
    g_state.modernJump.entry = ProbeSignature(kModernJump);
    const auto* load = static_cast<const std::byte*>(ProbeSignature(kJumpRef));
    if (!g_state.legacyJump.entry || !g_state.modernJump.entry || !load) return false;
    // Both verified builds use MOV RAX,[RIP+rel32] followed by CMP byte ptr [RAX+0x58],0.
    // Assert the compare instruction displacement matches kConVarValueOffset so layout drift fails loudly.
    if (load[0] != std::byte{0x48} || load[1] != std::byte{0x8B} || load[2] != std::byte{0x05} ||
        load[7] != std::byte{0x80} || load[8] != std::byte{0x78} ||
        load[9] != std::byte{kConVarValueOffset} || load[10] != std::byte{0x00}) {
        InvalidGamedata(kJumpRef.name());
        return false;
    }
    auto** ref = static_cast<ConVarData**>(DecodeConVarRefAddress(load));
    const auto* data = ref ? *ref : nullptr;
    if (!data || data->GetType() != EConVarType_Bool || !data->GetName() || std::strcmp(data->GetName(), "sv_autobunnyhopping") != 0) {
        InvalidGamedata(kJumpRef.name());
        return false;
    }
    g_state.jumpRef = ref;
    return true;
}

template <bool Legacy>
Result JumpGate(polyhook::HookHandle, polyhook::ParametersHandle params, std::int32_t,
                polyhook::ReturnHandle, Phase phase) noexcept {
    auto& hook = Legacy ? g_state.legacyJump : g_state.modernJump;
    auto& localInFlight = Legacy ? g_legacyLocalInFlight : g_modernLocalInFlight;
    DispatchDepthGuard guard(hook.dispatch.callbackDepth);
    struct PostLeave {
        PairedDispatchTracker& tracker;
        unsigned& local;
        bool active{};
        ~PostLeave() {
            if (active) tracker.LeavePost(local);
        }
    } postLeave{hook.dispatch, localInFlight, phase == Phase::Post};
    if (phase == Phase::Pre) {
        hook.dispatch.EnterPre(localInFlight);
    }
    if (std::this_thread::get_id() != g_state.gameThread) return Result::Ignored;
    auto& read = Legacy ? g_legacy : g_modern;
    const auto& other = Legacy ? g_modern : g_legacy;
    if (phase == Phase::Post) {
        if (read.nested) {
            --read.nested;
        } else if (read.original) {
            if (*g_state.jumpRef == read.written) *g_state.jumpRef = read.original;
            read.original = nullptr;
            read.written = nullptr;
        }
        return Result::Ignored;
    }
    if (read.original) {
        ++read.nested;
        return Result::Ignored;
    }
    try {
        if (!params || !g_state.jumpEligible || !*g_state.jumpRef) return Result::Ignored;
        auto* context = static_cast<std::byte*>(polyhook::GetArgument<void*>(params, 0));
        const auto offset = Legacy ? g_state.legacyContext.offset : g_state.modernContext.offset;
        if (!context) return Result::Ignored;
        auto* original = *g_state.jumpRef;
        auto* base = original == other.written ? other.original : original;
        if (!base) return Result::Ignored;
        auto* effective = base;
        if (Eligible(MovementPawn(context - offset), g_state.jumpEligible) &&
            reinterpret_cast<const std::byte*>(base)[kConVarValueOffset] == std::byte{0}) {
            // SourceSDK notes the registered allocation is trimmed to the type;
            // copy only through the first bool read, never sizeof(ConVarData).
            std::memcpy(read.view.data(), base, kConVarBoolViewSize);
            read.view[kConVarValueOffset] = std::byte{1};
            effective = reinterpret_cast<ConVarData*>(read.view.data());
        }
        if (original != effective) {
            read.original = original;
            read.written = effective;
            *g_state.jumpRef = effective;
        }
    } catch (...) {
        // An unavailable actor never receives the per-player view.
    }
    return Result::Ignored;
}

template <bool Legacy>
bool ConfigureJump(bool active, Hook& hook) {
    DetourSlot slot(hook.address, hook.handle);
    if (!active) {
        return slot.Remove(Phase::Pre, JumpGate<Legacy>) && slot.Remove(Phase::Post, JumpGate<Legacy>) && slot.Release();
    }
    using T = polyhook::DataType;
    const auto create = [&] {
        return polyhook::HookDetour(hook.entry, T::Void, {T::Pointer, T::Pointer}, -1,
                                   (Legacy ? kLegacyJump : kModernJump).name().data());
    };
    return slot.Acquire(hook.entry, create) && slot.Add(Phase::Post, JumpGate<Legacy>) && slot.Add(Phase::Pre, JumpGate<Legacy>);
}

bool DetachJump(bool allowDefer = false) {
    g_state.jumpEligible = nullptr;
    if (g_legacy.original || g_modern.original ||
        g_state.legacyJump.dispatch.IsBusy() || g_state.modernJump.dispatch.IsBusy()) {
        g_state.legacyJump.detachPending = true;
        g_state.modernJump.detachPending = true;
        g_deferredDetachReady.store(true, std::memory_order_release);
        return allowDefer;
    }
    const bool legacy = ConfigureJump<true>(false, g_state.legacyJump);
    const bool modern = ConfigureJump<false>(false, g_state.modernJump);
    if (legacy) g_state.legacyJump.detachPending = false;
    if (modern) g_state.modernJump.detachPending = false;
    return modern && legacy;
}

bool SetJump(bool active, Eligibility eligibility) {
    if (!active) return (!g_state.jumpEligible || g_state.jumpEligible == eligibility) && DetachJump(true);
    if (!eligibility || !ResolveJump()) return false;
    if (g_state.jumpEligible) return g_state.jumpEligible == eligibility;
    g_state.gameThread = std::this_thread::get_id();
    if (!ConfigureJump<true>(true, g_state.legacyJump) || !ConfigureJump<false>(true, g_state.modernJump)) {
        (void)DetachJump(false);
        return false;
    }
    g_state.legacyJump.detachPending = false;
    g_state.modernJump.detachPending = false;
    g_state.jumpEligible = eligibility;
    return true;
}

ConVarData** ResolveConVarSlot(SignatureKey key, EConVarType expectedType, const char* expectedName) {
    const auto* instruction = ProbeSignature(key);
    if (!instruction) return nullptr;
    auto** ref = static_cast<ConVarData**>(DecodeConVarRefAddress(instruction));
    const auto* data = ref ? *ref : nullptr;
    if (!data || data->GetType() != expectedType || !data->GetName() || std::strcmp(data->GetName(), expectedName) != 0) {
        InvalidGamedata(key.name());
        return nullptr;
    }
    return ref;
}

struct ConVarSlotSwap {
    alignas(ConVarData) std::array<std::byte, kConVarFloatViewSize> view{};
    ConVarData* original{};
    ConVarData* written{};
};

void RestoreSlot(ConVarData** slotRef, ConVarSlotSwap& swap) noexcept {
    if (!swap.original) return;
    if (slotRef && *slotRef == swap.written) {
        *slotRef = swap.original;
    }
    swap.original = nullptr;
    swap.written = nullptr;
}

bool SwapBoolSlot(ConVarData** slotRef, bool targetValue, ConVarSlotSwap& swap) noexcept {
    auto* original = slotRef ? *slotRef : nullptr;
    if (!original) return false;
    const auto targetByte = targetValue ? std::byte{1} : std::byte{0};
    if (reinterpret_cast<const std::byte*>(original)[kConVarValueOffset] == targetByte) {
        return false;
    }
    std::memcpy(swap.view.data(), original, kConVarBoolViewSize);
    swap.view[kConVarValueOffset] = targetByte;
    auto* written = reinterpret_cast<ConVarData*>(swap.view.data());
    swap.original = original;
    swap.written = written;
    *slotRef = written;
    return true;
}

bool SwapFloatSlot(ConVarData** slotRef, float targetValue, ConVarSlotSwap& swap) noexcept {
    auto* original = slotRef ? *slotRef : nullptr;
    if (!original || !ValidNonNegativeFloat(targetValue)) return false;
    float currentValue{};
    std::memcpy(&currentValue, reinterpret_cast<const std::byte*>(original) + kConVarValueOffset, sizeof(currentValue));
    if (currentValue == targetValue) {
        return false;
    }
    std::memcpy(swap.view.data(), original, kConVarFloatViewSize);
    std::memcpy(swap.view.data() + kConVarValueOffset, &targetValue, sizeof(targetValue));
    auto* written = reinterpret_cast<ConVarData*>(swap.view.data());
    swap.original = original;
    swap.written = written;
    *slotRef = written;
    return true;
}

struct NoSpreadFrame {
    ConVarSlotSwap swap{};
    unsigned nested{};
};
thread_local NoSpreadFrame g_noSpread;

bool ResolveWeaponNoSpread() {
    if (g_state.noSpreadRef) return true;
    if (!ResolveActor() ||
        !ResolveSchemaField("CBaseEntity", "m_hOwnerEntity", sizeof(std::uint32_t), g_state.ownerEntity)) {
        return false;
    }
    g_state.weaponNoSpread.entry = ProbeSignature(SignatureKey{"FunRounds::WeaponGetInaccuracy"});
    auto** slotRef = ResolveConVarSlot(SignatureKey{"FunRounds::WeaponNoSpreadConVarLoad"}, EConVarType_Bool, "weapon_accuracy_nospread");
    if (!g_state.weaponNoSpread.entry || !slotRef) return false;
    g_state.noSpreadRef = slotRef;
    return true;
}

Result WeaponNoSpreadGate(polyhook::HookHandle, polyhook::ParametersHandle params, std::int32_t,
                          polyhook::ReturnHandle, Phase phase) noexcept {
    DispatchDepthGuard guard(g_state.weaponNoSpread.dispatch.callbackDepth);
    struct PostLeave {
        bool active{};
        ~PostLeave() {
            if (active) g_state.weaponNoSpread.dispatch.LeavePost(g_noSpreadLocalInFlight);
        }
    } postLeave{phase == Phase::Post};
    if (phase == Phase::Pre) {
        g_state.weaponNoSpread.dispatch.EnterPre(g_noSpreadLocalInFlight);
    }
    if (std::this_thread::get_id() != g_state.gameThread) return Result::Ignored;
    if (phase == Phase::Post) {
        if (g_noSpread.nested) {
            --g_noSpread.nested;
        } else {
            RestoreSlot(g_state.noSpreadRef, g_noSpread.swap);
        }
        return Result::Ignored;
    }
    if (g_noSpread.swap.original) {
        ++g_noSpread.nested;
        return Result::Ignored;
    }
    try {
        if (!params || !g_state.noSpreadQuery || !g_state.noSpreadRef) return Result::Ignored;
        auto* weapon = static_cast<std::byte*>(polyhook::GetArgument<void*>(params, 0));
        if (!weapon) return Result::Ignored;
        std::uint32_t ownerBits{};
        std::memcpy(&ownerBits, weapon + g_state.ownerEntity.offset, sizeof(ownerBits));
        auto* pawn = static_cast<std::byte*>(EntityFromHandle(ToApiHandle(ownerBits)));
        std::int32_t slot{}, pawnHandle{}, controllerHandle{};
        if (!ResolvePlayerIdentity(pawn, g_state.controller, slot, pawnHandle, controllerHandle)) return Result::Ignored;
        const auto overrideValue = NormalizeTriStateBool(g_state.noSpreadQuery(slot, pawnHandle, controllerHandle));
        if (overrideValue.has_value()) {
            (void)SwapBoolSlot(g_state.noSpreadRef, *overrideValue, g_noSpread.swap);
        }
    } catch (...) {
    }
    return Result::Ignored;
}

bool ConfigureWeaponNoSpread(bool active) {
    DetourSlot slot(g_state.weaponNoSpread.address, g_state.weaponNoSpread.handle);
    if (!active) {
        return slot.Remove(Phase::Pre, WeaponNoSpreadGate) &&
               slot.Remove(Phase::Post, WeaponNoSpreadGate) && slot.Release();
    }
    using T = polyhook::DataType;
    const auto create = [&] {
        return polyhook::HookDetour(g_state.weaponNoSpread.entry, T::Float, {T::Pointer, T::Pointer, T::Pointer},
                                    -1, "FunRounds::WeaponGetInaccuracy");
    };
    return slot.Acquire(g_state.weaponNoSpread.entry, create) &&
           slot.Add(Phase::Post, WeaponNoSpreadGate) && slot.Add(Phase::Pre, WeaponNoSpreadGate);
}

bool DetachWeaponNoSpread(bool allowDefer = false) {
    g_state.noSpreadQuery = nullptr;
    if (g_noSpread.swap.original || g_state.weaponNoSpread.dispatch.IsBusy()) {
        g_state.weaponNoSpread.detachPending = true;
        g_deferredDetachReady.store(true, std::memory_order_release);
        return allowDefer;
    }
    const bool clean = ConfigureWeaponNoSpread(false);
    if (clean) g_state.weaponNoSpread.detachPending = false;
    return clean;
}

bool SetWeaponNoSpread(bool active, NoSpreadQuery query) {
    if (!active) return (!g_state.noSpreadQuery || g_state.noSpreadQuery == query) && DetachWeaponNoSpread(true);
    if (!query || !ResolveWeaponNoSpread()) return false;
    if (g_state.noSpreadQuery) return g_state.noSpreadQuery == query;
    g_state.gameThread = std::this_thread::get_id();
    if (!ConfigureWeaponNoSpread(true)) {
        (void)DetachWeaponNoSpread(false);
        return false;
    }
    g_state.weaponNoSpread.detachPending = false;
    g_state.noSpreadQuery = query;
    return true;
}

struct MovementConVarFrame {
    std::array<ConVarSlotSwap, kMovementConVarCount> slots{};
    bool active{};
    unsigned nested{};
};
thread_local MovementConVarFrame g_movementConVars;

bool ResolveMovementConVars() {
    if (g_state.movementConVarRefs[0]) return true;
    if (!ResolveActor()) return false;
    auto* entry = ProbeSignature(SignatureKey{"FunRounds::PlayerFreezeProcessMovement"});
    std::array<ConVarData**, kMovementConVarCount> refs{
        ResolveConVarSlot(SignatureKey{"FunRounds::EnableBunnyhoppingConVarLoad"}, EConVarType_Bool, "sv_enablebunnyhopping"),
        ResolveConVarSlot(SignatureKey{"FunRounds::AccelUseWeaponSpeedConVarLoad"}, EConVarType_Bool, "sv_accelerate_use_weapon_speed"),
        ResolveConVarSlot(SignatureKey{"FunRounds::StaminaMaxConVarLoad"}, EConVarType_Float32, "sv_staminamax"),
        ResolveConVarSlot(SignatureKey{"FunRounds::StaminaJumpCostConVarLoad"}, EConVarType_Float32, "sv_staminajumpcost"),
        ResolveConVarSlot(SignatureKey{"FunRounds::StaminaLandCostConVarLoad"}, EConVarType_Float32, "sv_staminalandcost"),
        ResolveConVarSlot(SignatureKey{"FunRounds::AccelerateConVarLoad"}, EConVarType_Float32, "sv_accelerate"),
        ResolveConVarSlot(SignatureKey{"FunRounds::FrictionConVarLoad"}, EConVarType_Float32, "sv_friction"),
        ResolveConVarSlot(kJumpRef, EConVarType_Bool, "sv_autobunnyhopping"),
    };
    if (!entry) return false;
    for (auto** ref : refs) {
        if (!ref) return false;
    }
    g_state.movementConVars.entry = entry;
    g_state.movementConVarRefs = refs;
    return true;
}

Result MovementConVarGate(polyhook::HookHandle, polyhook::ParametersHandle params, std::int32_t,
                          polyhook::ReturnHandle, Phase phase) noexcept {
    DispatchDepthGuard guard(g_state.movementConVars.dispatch.callbackDepth);
    struct PostLeave {
        bool active{};
        ~PostLeave() {
            if (active) g_state.movementConVars.dispatch.LeavePost(g_movementConVarsLocalInFlight);
        }
    } postLeave{phase == Phase::Post};
    if (phase == Phase::Pre) {
        g_state.movementConVars.dispatch.EnterPre(g_movementConVarsLocalInFlight);
    }
    if (std::this_thread::get_id() != g_state.gameThread) return Result::Ignored;
    if (phase == Phase::Post) {
        if (g_movementConVars.nested) {
            --g_movementConVars.nested;
        } else if (g_movementConVars.active) {
            for (std::size_t i = kMovementConVarCount; i > 0; --i) {
                const auto idx = i - 1;
                RestoreSlot(g_state.movementConVarRefs[idx], g_movementConVars.slots[idx]);
            }
            g_movementConVars.active = false;
        }
        return Result::Ignored;
    }
    if (g_movementConVars.active) {
        ++g_movementConVars.nested;
        return Result::Ignored;
    }
    try {
        if (!params || !g_state.movementConVarQuery || !g_state.movementConVarRefs[0]) return Result::Ignored;
        auto* services = static_cast<std::byte*>(polyhook::GetArgument<void*>(params, 0));
        std::int32_t slot{}, pawnHandle{}, controllerHandle{};
        if (!ResolvePlayerIdentity(MovementPawn(services), g_state.controller, slot, pawnHandle, controllerHandle)) return Result::Ignored;

        bool enableBunnyhop = false;
        bool accelUseWeaponSpeed = false;
        float staminaMax = 0.0F;
        float staminaJumpCost = 0.0F;
        float staminaLandCost = 0.0F;
        float accelerate = 0.0F;
        float friction = 0.0F;
        const auto mask = g_state.movementConVarQuery(
            slot, pawnHandle, controllerHandle,
            enableBunnyhop, accelUseWeaponSpeed, staminaMax, staminaJumpCost, staminaLandCost, accelerate, friction);
        if ((mask & kAllMovementConVarBits) == 0) return Result::Ignored;

        bool swapped = false;
        if (mask & kEnableBunnyhoppingBit) swapped |= SwapBoolSlot(g_state.movementConVarRefs[0], enableBunnyhop, g_movementConVars.slots[0]);
        if (mask & kAccelUseWeaponSpeedBit) swapped |= SwapBoolSlot(g_state.movementConVarRefs[1], accelUseWeaponSpeed, g_movementConVars.slots[1]);
        if (mask & kStaminaMaxBit) swapped |= SwapFloatSlot(g_state.movementConVarRefs[2], staminaMax, g_movementConVars.slots[2]);
        if (mask & kStaminaJumpCostBit) swapped |= SwapFloatSlot(g_state.movementConVarRefs[3], staminaJumpCost, g_movementConVars.slots[3]);
        if (mask & kStaminaLandCostBit) swapped |= SwapFloatSlot(g_state.movementConVarRefs[4], staminaLandCost, g_movementConVars.slots[4]);
        if (mask & kAccelerateBit) swapped |= SwapFloatSlot(g_state.movementConVarRefs[5], accelerate, g_movementConVars.slots[5]);
        if (mask & kFrictionBit) swapped |= SwapFloatSlot(g_state.movementConVarRefs[6], friction, g_movementConVars.slots[6]);
        if (mask & kDisableAutoBunnyhopBit) swapped |= SwapBoolSlot(g_state.movementConVarRefs[7], false, g_movementConVars.slots[7]);
        g_movementConVars.active = swapped;
    } catch (...) {
    }
    return Result::Ignored;
}

bool ConfigureMovementConVars(bool active) {
    DetourSlot slot(g_state.movementConVars.address, g_state.movementConVars.handle);
    if (!active) {
        return slot.Remove(Phase::Pre, MovementConVarGate) &&
               slot.Remove(Phase::Post, MovementConVarGate) && slot.Release();
    }
    using T = polyhook::DataType;
    const auto create = [&] {
        return polyhook::HookDetour(g_state.movementConVars.entry, T::Void, {T::Pointer, T::Pointer},
                                    -1, "FunRounds::PlayerFreezeProcessMovement");
    };
    return slot.Acquire(g_state.movementConVars.entry, create, true) &&
           slot.Add(Phase::Post, MovementConVarGate) && slot.Add(Phase::Pre, MovementConVarGate);
}

bool DetachMovementConVars(bool allowDefer = false) {
    g_state.movementConVarQuery = nullptr;
    if (g_movementConVars.active || g_state.movementConVars.dispatch.IsBusy() ||
        g_state.movement.dispatch.IsBusy()) {
        g_state.movementConVars.detachPending = true;
        g_deferredDetachReady.store(true, std::memory_order_release);
        return allowDefer;
    }
    const bool clean = ConfigureMovementConVars(false);
    if (clean) g_state.movementConVars.detachPending = false;
    return clean;
}

bool SetMovementConVars(bool active, MovementConVarQuery query) {
    if (!active) return (!g_state.movementConVarQuery || g_state.movementConVarQuery == query) && DetachMovementConVars(true);
    if (!query || !ResolveMovementConVars()) return false;
    if (g_state.movementConVarQuery) return g_state.movementConVarQuery == query;
    g_state.gameThread = std::this_thread::get_id();
    if (!ConfigureMovementConVars(true)) {
        (void)DetachMovementConVars(false);
        return false;
    }
    g_state.movementConVars.detachPending = false;
    g_state.movementConVarQuery = query;
    return true;
}

}

bool ShutdownPlayerMovementPolicies() noexcept {
    try {
        const auto freeze = DetachFreeze(false);
        const auto jump = DetachJump(false);
        const auto noSpread = DetachWeaponNoSpread(false);
        const auto movementConVars = DetachMovementConVars(false);
        if (!freeze || !jump || !noSpread || !movementConVars) return false;
        g_state.Reset();
        return true;
    } catch (...) {
        return false;
    }
}

void FlushDeferredPlayerMovementPolicyDetaches() noexcept {
    if (!g_deferredDetachReady.exchange(false, std::memory_order_acq_rel)) return;
    try {
        bool retry = false;
        if (g_state.permission.detachPending || g_state.movement.detachPending) {
            if (g_state.freezeEligible != nullptr) {
                g_state.permission.detachPending = false;
                g_state.movement.detachPending = false;
            } else if (!DetachFreeze(false)) {
                retry = true;
            }
        }
        if (g_state.legacyJump.detachPending || g_state.modernJump.detachPending) {
            if (g_state.jumpEligible != nullptr) {
                g_state.legacyJump.detachPending = false;
                g_state.modernJump.detachPending = false;
            } else if (!DetachJump(false)) {
                retry = true;
            }
        }
        if (g_state.weaponNoSpread.detachPending) {
            if (g_state.noSpreadQuery != nullptr) {
                g_state.weaponNoSpread.detachPending = false;
            } else if (!DetachWeaponNoSpread(false)) {
                retry = true;
            }
        }
        if (g_state.movementConVars.detachPending) {
            if (g_state.movementConVarQuery != nullptr) {
                g_state.movementConVars.detachPending = false;
            } else if (!DetachMovementConVars(false)) {
                retry = true;
            }
        }
        if (retry) {
            g_deferredDetachReady.store(true, std::memory_order_release);
        }
    } catch (...) {
        g_deferredDetachReady.store(true, std::memory_order_release);
    }
}

}

extern "C" PLUGIN_API bool HasPlayerFreezeMovementSupport() noexcept {
    try { return funrounds::native::detail::ResolveFreeze(); } catch (...) { return false; }
}

extern "C" PLUGIN_API bool SetPlayerFreezeMovement(bool active, funrounds::native::detail::Eligibility eligibility) noexcept {
    try { return funrounds::native::detail::SetFreeze(active, eligibility); } catch (...) { return false; }
}

extern "C" PLUGIN_API bool HasPlayerAutoJumpSupport() noexcept {
    try { return funrounds::native::detail::ResolveJump(); } catch (...) { return false; }
}

extern "C" PLUGIN_API bool SetPlayerAutoJump(bool active, funrounds::native::detail::Eligibility eligibility) noexcept {
    try { return funrounds::native::detail::SetJump(active, eligibility); } catch (...) { return false; }
}

extern "C" PLUGIN_API bool HasPlayerWeaponNoSpreadSupport() noexcept {
    try { return funrounds::native::detail::ResolveWeaponNoSpread(); } catch (...) { return false; }
}

extern "C" PLUGIN_API bool SetPlayerWeaponNoSpread(bool active, funrounds::native::detail::NoSpreadQuery query) noexcept {
    try { return funrounds::native::detail::SetWeaponNoSpread(active, query); } catch (...) { return false; }
}

extern "C" PLUGIN_API bool HasPlayerMovementConVarSupport() noexcept {
    try { return funrounds::native::detail::ResolveMovementConVars(); } catch (...) { return false; }
}

extern "C" PLUGIN_API bool SetPlayerMovementConVars(bool active, funrounds::native::detail::MovementConVarQuery query) noexcept {
    try { return funrounds::native::detail::SetMovementConVars(active, query); } catch (...) { return false; }
}
