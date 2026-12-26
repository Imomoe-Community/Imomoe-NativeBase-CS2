// Copyright (C) 2026 Mai Ooizumi
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "target_attack.hpp"

#include <atomic>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <thread>
#include <cstrike15/usercmd.h>
#include <engine/igameeventsystem.h>
#include <entity2/entityinstance.h>
#include <networksystem/inetworkmessages.h>
#include <networksystem/inetworkserializer.h>
#include <networkvar.h>
#include <plugin_export.h>
#include <polyhook/polyhook.hpp>

#include "assist_command_policy.hpp"
#include "detour_slot.hpp"
#include "engine.hpp"
#include "entity_handle.hpp"
#include "target_attack_policy.hpp"

namespace funrounds::native::detail {
namespace {

using WeaponCommand = void (*)(std::int32_t playerSlot, std::int32_t pawn);
using Phase = polyhook::CallbackType;
using Result = polyhook::ResultType;
using PostEventAbstractFn = void (IGameEventSystem::*)(
    CSplitScreenSlot, bool, int, const uint64*,
    INetworkMessageInternal*, const CNetMessage*, unsigned long, NetChannelBufType_t);
constexpr auto kRunCommand = SignatureKey{"FunRounds::RunPlayerCommand"};
constexpr std::string_view kFireBulletsMessageName = "CMsgTEFireBullets";

void* entry{};
polyhook::HookHandle hook{};
AttackPolicies attackPolicies;
WeaponCommand weaponCommand{};
IGameEventSystem* g_gameEventSystem{};
std::int32_t g_fireBulletsMessageId{-1};
bool g_assistPostAttached{};
bool g_fireBulletsHookAttached{};
PairedDispatchTracker g_commandDispatch;
thread_local unsigned g_commandLocalInFlight{};
std::atomic<unsigned> g_fireBulletsDispatchDepth{};
std::atomic<bool> g_deferredDetachReady{};
bool g_attackFilterDetachPending{};
bool g_assistAudioDetachPending{};
bool g_weaponCommandDetachPending{};
std::thread::id gameThread{};
SchemaField chain{};
SchemaField pawnController{};
int currentCommandOffset{-1};
struct CommandIdentity {
    std::int32_t pawn{-1};
    std::int32_t slot{-1};
};
thread_local CommandIdentity currentWeaponCommand;
thread_local SynthesizedAttackScopeStack g_synthesizedAttackScope;

void* Resolve() {
    if (!(EnsureEngine() && __polyhook_HookDetour && __polyhook_FindDetour &&
        __polyhook_AddCallback && __polyhook_RemoveCallback && __polyhook_IsCallbackRegistered &&
        __polyhook_AreCallbacksRegistered && __polyhook_UnhookDetour && __polyhook_GetArgumentPointer &&
        ResolvePlayerPawnComponentChain(chain))) return nullptr;
    return ProbeSignature(kRunCommand);
}

bool EnsurePawnControllerSchema() {
    if (pawnController.size == sizeof(std::uint32_t)) return true;
    return ResolveSchemaField("CBasePlayerPawn", "m_hController", sizeof(std::uint32_t), pawnController);
}

polyhook::HookHandle ResolvePostEventHook() {
    if (!EnsureEngine() || !__s2sdk_QueryInterface || !__polyhook_FindVirtual2 ||
        !__polyhook_AddCallback || !__polyhook_RemoveCallback || !__polyhook_IsCallbackRegistered ||
        !__polyhook_GetArgumentPointer || !__polyhook_GetArgumentInt32 || !__polyhook_SetArgumentInt32) {
        return nullptr;
    }
    if (!g_gameEventSystem) {
        g_gameEventSystem = static_cast<IGameEventSystem*>(
            s2sdk::QueryInterface("engine2", GAMEEVENTSYSTEM_INTERFACE_VERSION));
    }
    if (!g_gameEventSystem) return nullptr;
    auto postEvent = static_cast<PostEventAbstractFn>(&IGameEventSystem::PostEventAbstract);
    return polyhook::FindVirtual2(g_gameEventSystem, reinterpret_cast<void*&>(postEvent));
}

std::int32_t ResolveFireBulletsMessageId() noexcept {
    if (g_fireBulletsMessageId > 0) return g_fireBulletsMessageId;
    if (!EnsureEngine() || !__s2sdk_QueryInterface) return -1;
    try {
        auto* const messages = static_cast<INetworkMessages*>(
            s2sdk::QueryInterface("networksystem", NETWORKMESSAGES_INTERFACE_VERSION));
        if (!messages) return -1;
        std::string query(kFireBulletsMessageName);
        query.append(" [");
        auto* const serializer = messages->FindNetworkMessagePartial(query.c_str());
        if (!serializer || serializer->m_MessageId <= 0) return -1;
        const char* const registered = serializer->m_szName.Get();
        if (!registered || !std::string_view(registered).starts_with(query)) return -1;
        g_fireBulletsMessageId = serializer->m_MessageId;
        return g_fireBulletsMessageId;
    } catch (...) {
        return -1;
    }
}

bool ResolveCommandAssistSupport() {
    return Resolve() != nullptr && EnsurePawnControllerSchema() && ResolvePostEventHook() != nullptr &&
           ResolveFireBulletsMessageId() > 0;
}

std::int32_t ResolveControllerSlotFromPawn(const void* pawn) noexcept {
    if (!pawn || pawnController.size != sizeof(std::uint32_t)) return -1;
    std::uint32_t controllerHandle{};
    std::memcpy(&controllerHandle, static_cast<const std::byte*>(pawn) + pawnController.offset, sizeof(controllerHandle));
    const auto controllerId = ToApiHandle(controllerHandle);
    if (!IsPlayerController(controllerId)) return -1;
    auto* controller = static_cast<CEntityInstance*>(EntityFromHandle(controllerId));
    if (!controller) return -1;
    return controller->GetRefEHandle().GetEntryIndex() - 1;
}

Result FilterAttack(polyhook::HookHandle, polyhook::ParametersHandle args, std::int32_t,
                    polyhook::ReturnHandle, Phase) noexcept {
    DispatchDepthGuard guard(g_commandDispatch.callbackDepth);
    g_commandDispatch.EnterPre(g_commandLocalInFlight);
    const bool trackSynthesized =
        g_assistPostAttached && attackPolicies.Assist() != nullptr && gameThread == std::this_thread::get_id();
    if (trackSynthesized) g_synthesizedAttackScope.Push(-1);
    if (!args || !attackPolicies || gameThread != std::this_thread::get_id()) return Result::Ignored;
    try {
        auto* service = static_cast<std::byte*>(polyhook::GetArgument<void*>(args, 0));
        auto* cmd = static_cast<CCSGOUserCmd*>(polyhook::GetArgument<void*>(args, 1));
        if (!service || !cmd) return Result::Ignored;
        auto* pawn = reinterpret_cast<CNetworkVarChainer*>(service + chain.offset)->GetObject();
        const auto handle = HandleFromEntity(pawn);
        if (handle == -1) return Result::Ignored;
        constexpr std::uint64_t attack = IN_ATTACK | IN_ATTACK2;
        const auto raw = RawAttackButtons(*cmd, attack);
        const auto mask = attackPolicies.SuppressionMask(handle, raw, attack);
        if (mask) StripAttackButtons(*cmd, mask, IN_ATTACK, IN_ATTACK2);
        if (const auto assist = attackPolicies.Assist(); assist && cmd->has_base()) {
            auto [pitch, yaw] = ReadAssistAngles(cmd->base());
            std::uint64_t injectButtons = 0;
            std::uint64_t clearButtons = 0;
            const auto flags = assist(handle, raw, mask, pitch, yaw, injectButtons, clearButtons);
            if ((flags & kAssistApplyButtons) != 0 && (injectButtons != 0 || clearButtons != 0)) {
                ApplyAssistButtons(*cmd, injectButtons, clearButtons, mask, IN_ATTACK, IN_ATTACK2);
            }
            if ((flags & kAssistApplyAngles) != 0) {
                ApplyAssistAngles(*cmd, pitch, yaw, (flags & kAssistMovementFix) != 0, (flags & kAssistPitchOnly) != 0);
            }
            if (mask != 0 && (flags & kAssistApplyButtons) != 0) {
                StripAttackButtons(*cmd, mask, IN_ATTACK, IN_ATTACK2);
            }
            if (trackSynthesized && IsSynthesizedPrimaryAttack(raw, mask, flags, injectButtons, clearButtons)) {
                g_synthesizedAttackScope.SetTop(ResolveControllerSlotFromPawn(pawn));
            }
        }
    } catch (...) {
        // A command callback cannot unwind through the engine.
    }
    return Result::Ignored;
}

Result FinishAttackFilterScope(polyhook::HookHandle, polyhook::ParametersHandle, std::int32_t,
                               polyhook::ReturnHandle, Phase) noexcept {
    DispatchDepthGuard guard(g_commandDispatch.callbackDepth);
    g_commandDispatch.LeavePost(g_commandLocalInFlight);
    return Result::Ignored;
}

Result FinishAssistCommandScope(polyhook::HookHandle, polyhook::ParametersHandle, std::int32_t,
                                polyhook::ReturnHandle, Phase) noexcept {
    DispatchDepthGuard guard(g_commandDispatch.callbackDepth);
    if (g_assistPostAttached && gameThread == std::this_thread::get_id()) {
        g_synthesizedAttackScope.Pop();
    }
    return Result::Ignored;
}

Result RestoreSynthesizedFireBullets(polyhook::HookHandle, polyhook::ParametersHandle params, std::int32_t,
                                     polyhook::ReturnHandle, Phase) noexcept {
    DispatchDepthGuard guard(g_fireBulletsDispatchDepth);
    const auto shooterSlot = g_synthesizedAttackScope.ActiveSlot();
    if (shooterSlot < 0 || !params || gameThread != std::this_thread::get_id()) return Result::Ignored;
    try {
        if (g_fireBulletsMessageId <= 0) return Result::Ignored;
        auto* message = polyhook::GetArgument<INetworkMessageInternal*>(params, 5);
        const auto* info = message ? message->GetNetMessageInfo() : nullptr;
        if (!info || info->m_MessageId != g_fireBulletsMessageId) return Result::Ignored;
        auto* clients = polyhook::GetArgument<std::uint64_t*>(params, 4);
        if (!clients) return Result::Ignored;
        auto clientCount = polyhook::GetArgument<std::int32_t>(params, 3);
        const auto previousCount = clientCount;
        RestoreFireBulletsRecipient(shooterSlot, clientCount, *clients);
        if (clientCount != previousCount) {
            polyhook::SetArgumentInt32(params, 3, clientCount);
        }
    } catch (...) {
        // PostEventAbstract cannot unwind through engine2.
    }
    return Result::Ignored;
}

Result DispatchWeaponCommand(polyhook::HookHandle, polyhook::ParametersHandle args, std::int32_t,
                             polyhook::ReturnHandle, Phase) noexcept {
    DispatchDepthGuard guard(g_commandDispatch.callbackDepth);
    if (!args || !weaponCommand || gameThread != std::this_thread::get_id()) return Result::Ignored;
    try {
        auto* service = static_cast<std::byte*>(polyhook::GetArgument<void*>(args, 0));
        const auto* cmd = polyhook::GetArgument<void*>(args, 1);
        if (!service || !cmd) return Result::Ignored;
        auto* pawn = reinterpret_cast<CNetworkVarChainer*>(service + chain.offset)->GetObject();
        const auto handle = HandleFromEntity(pawn);
        if (handle == -1) return Result::Ignored;
        std::uint32_t controllerHandle;
        std::memcpy(&controllerHandle, reinterpret_cast<const std::byte*>(pawn) + pawnController.offset, sizeof(controllerHandle));
        const auto controllerId = ToApiHandle(controllerHandle);
        if (!IsPlayerController(controllerId)) return Result::Ignored;
        auto* controller = static_cast<CEntityInstance*>(EntityFromHandle(controllerId));
        if (!controller) return Result::Ignored;
        const void* current{};
        std::memcpy(&current, reinterpret_cast<const std::byte*>(controller) + currentCommandOffset, sizeof(current));
        // The controller installs this exact command around the movement call.
        // Native hitscan lag compensation dereferences it for human players.
        if (current != cmd) return Result::Ignored;
        struct CommandScope {
            CommandIdentity previous{currentWeaponCommand};
            ~CommandScope() { currentWeaponCommand = previous; }
        } scope;
        const auto slot = controller->GetRefEHandle().GetEntryIndex() - 1;
        currentWeaponCommand = {handle, slot};
        weaponCommand(slot, handle);
    } catch (...) {
        // A command callback cannot unwind through the engine.
    }
    return Result::Ignored;
}

bool AcquireCommandHook(void* address) {
    DetourSlot slot(entry, hook);
    using T = polyhook::DataType;
    return slot.Acquire(address, [&] {
        return polyhook::HookDetour(address, T::Pointer, {T::Pointer, T::Pointer}, -1, kRunCommand.name().data());
    });
}

bool DetachAttackFilterNow() {
    if (g_commandDispatch.IsBusy()) {
        g_attackFilterDetachPending = true;
        g_deferredDetachReady.store(true, std::memory_order_release);
        return false;
    }
    DetourSlot slot(entry, hook);
    const bool clean = slot.Remove(Phase::Pre, FilterAttack) &&
                       slot.Remove(Phase::Post, FinishAttackFilterScope) && slot.Release();
    if (clean) g_attackFilterDetachPending = false;
    return clean;
}

bool DetachAttackFilter(bool allowDefer) {
    if (g_commandDispatch.IsBusy()) {
        g_attackFilterDetachPending = true;
        g_deferredDetachReady.store(true, std::memory_order_release);
        return allowDefer;
    }
    return DetachAttackFilterNow();
}

bool DetachAttackFilterDeferred() { return DetachAttackFilter(true); }
bool DetachAttackFilterImmediate() { return DetachAttackFilter(false); }

bool AttachAttackFilter() {
    if (!AcquireCommandHook(Resolve())) return false;
    DetourSlot slot(entry, hook);
    if (!slot.Add(Phase::Post, FinishAttackFilterScope) || !slot.Add(Phase::Pre, FilterAttack)) {
        (void)DetachAttackFilterNow();
        return false;
    }
    g_attackFilterDetachPending = false;
    gameThread = std::this_thread::get_id();
    return true;
}

bool DetachAssistAudioHooks(bool detachFireBullets, bool detachCommandPost, bool allowDefer) {
    if (detachCommandPost) {
        g_synthesizedAttackScope.Reset();
    }
    bool eventClean = true;
    if (detachFireBullets && g_fireBulletsHookAttached) {
        if (g_fireBulletsDispatchDepth.load(std::memory_order_acquire) != 0) {
            g_assistAudioDetachPending = true;
            g_deferredDetachReady.store(true, std::memory_order_release);
            eventClean = allowDefer;
        } else if (g_gameEventSystem && __polyhook_FindVirtual2 && __polyhook_IsCallbackRegistered && __polyhook_RemoveCallback) {
            auto postEvent = static_cast<PostEventAbstractFn>(&IGameEventSystem::PostEventAbstract);
            const auto eventHook = polyhook::FindVirtual2(g_gameEventSystem, reinterpret_cast<void*&>(postEvent));
            if (eventHook && polyhook::IsCallbackRegistered(eventHook, Phase::Pre, RestoreSynthesizedFireBullets)) {
                (void)polyhook::RemoveCallback(eventHook, Phase::Pre, RestoreSynthesizedFireBullets);
                eventClean = !polyhook::IsCallbackRegistered(eventHook, Phase::Pre, RestoreSynthesizedFireBullets);
            }
            if (eventClean) {
                g_fireBulletsHookAttached = false;
            }
        } else {
            eventClean = false;
        }
    }
    bool postClean = true;
    if (detachCommandPost && g_assistPostAttached) {
        if (g_commandDispatch.IsBusy()) {
            g_assistAudioDetachPending = true;
            g_deferredDetachReady.store(true, std::memory_order_release);
            postClean = allowDefer;
        } else {
            postClean = DetourSlot(entry, hook).Remove(Phase::Post, FinishAssistCommandScope);
            if (postClean) {
                g_assistPostAttached = false;
                g_synthesizedAttackScope.Reset();
            }
        }
    }
    if (!g_fireBulletsHookAttached && !g_assistPostAttached) {
        g_assistAudioDetachPending = false;
        g_gameEventSystem = nullptr;
        g_fireBulletsMessageId = -1;
    }
    return eventClean && postClean;
}

bool AttachAssistAudioHooks() {
    if (!ResolveCommandAssistSupport() || !AcquireCommandHook(Resolve())) return false;
    if (!g_assistPostAttached) {
        if (!DetourSlot(entry, hook).Add(Phase::Post, FinishAssistCommandScope)) return false;
        g_synthesizedAttackScope.Reset();
        g_assistPostAttached = true;
    } else {
        g_synthesizedAttackScope.Reset();
    }
    if (!g_fireBulletsHookAttached) {
        const auto eventHook = ResolvePostEventHook();
        if (!eventHook) return false;
        if (!polyhook::IsCallbackRegistered(eventHook, Phase::Pre, RestoreSynthesizedFireBullets)) {
            (void)polyhook::AddCallback(eventHook, Phase::Pre, RestoreSynthesizedFireBullets);
        }
        if (!polyhook::IsCallbackRegistered(eventHook, Phase::Pre, RestoreSynthesizedFireBullets)) return false;
        g_fireBulletsHookAttached = true;
    }
    g_assistAudioDetachPending = false;
    gameThread = std::this_thread::get_id();
    return true;
}

bool DetachWeaponCommand(bool allowDefer) noexcept {
    try {
        weaponCommand = nullptr;
        if (g_commandDispatch.IsBusy()) {
            g_weaponCommandDetachPending = true;
            g_deferredDetachReady.store(true, std::memory_order_release);
            return allowDefer;
        }
        DetourSlot slot(entry, hook);
        const bool clean = slot.Remove(Phase::Post, DispatchWeaponCommand) && slot.Release();
        if (clean) g_weaponCommandDetachPending = false;
        return clean;
    } catch (...) {
        return false;
    }
}

bool AttachWeaponCommand(WeaponCommand callback) {
    if (!callback) return false;
    if (weaponCommand) return weaponCommand == callback;
    if (!HasNativeWeaponCommand() || !AcquireCommandHook(Resolve())) return false;
    if (!DetourSlot(entry, hook).Add(Phase::Post, DispatchWeaponCommand)) {
        (void)DetachWeaponCommand(false);
        return false;
    }
    g_weaponCommandDetachPending = false;
    gameThread = std::this_thread::get_id();
    weaponCommand = callback;
    return true;
}

bool DisableCommandAssist(bool allowDefer) noexcept {
    try {
        const bool policyClean = attackPolicies.SetAssist(
            nullptr, AttachAttackFilter, allowDefer ? DetachAttackFilterDeferred : DetachAttackFilterImmediate);
        const bool hadCommandPost = g_assistPostAttached;
        const bool audioClean = DetachAssistAudioHooks(true, true, allowDefer);
        bool commandClean = true;
        if (hadCommandPost && !g_assistPostAttached) {
            if (g_commandDispatch.IsBusy()) {
                g_assistAudioDetachPending = true;
                g_deferredDetachReady.store(true, std::memory_order_release);
                commandClean = allowDefer;
            } else {
                commandClean = DetourSlot(entry, hook).Release();
                if (!commandClean && allowDefer) {
                    g_assistAudioDetachPending = true;
                    g_deferredDetachReady.store(true, std::memory_order_release);
                }
            }
        }
        return policyClean && audioClean && commandClean;
    } catch (...) {
        return false;
    }
}

}  // namespace

bool ShutdownTargetAttack() noexcept {
    try {
        return attackPolicies.SetBlock(nullptr, AttachAttackFilter, DetachAttackFilterImmediate);
    } catch (...) {
        return false;
    }
}

bool ShutdownAttackInputFilter() noexcept {
    try {
        return attackPolicies.SetFilter(nullptr, AttachAttackFilter, DetachAttackFilterImmediate);
    } catch (...) {
        return false;
    }
}

bool ShutdownCommandAssist() noexcept {
    return DisableCommandAssist(false);
}

bool HasNativeWeaponCommand() noexcept {
    try {
        if (currentCommandOffset > 0) return true;
        if (!Resolve() || !EnsurePawnControllerSchema())
            return false;
        currentCommandOffset = ProbeOffset(OffsetKey{"FunRounds::PlayerControllerCurrentCommand"});
        return currentCommandOffset > 0;
    } catch (...) {
        return false;
    }
}

std::int32_t NativeWeaponCommandSlot(std::int32_t pawn) noexcept {
    return pawn == currentWeaponCommand.pawn ? currentWeaponCommand.slot : -1;
}

bool ShutdownNativeWeaponCommand() noexcept {
    return DetachWeaponCommand(false);
}

void FlushDeferredTargetAttackDetaches() noexcept {
    if (!g_deferredDetachReady.exchange(false, std::memory_order_acq_rel)) return;
    try {
        bool retry = false;
        if (g_attackFilterDetachPending) {
            if (attackPolicies) {
                g_attackFilterDetachPending = false;
            } else if (!DetachAttackFilterNow()) {
                retry = true;
            }
        }
        if (g_assistAudioDetachPending) {
            if (attackPolicies.Assist() != nullptr) {
                g_assistAudioDetachPending = false;
            } else {
                const bool audioClean = DetachAssistAudioHooks(true, true, false);
                bool releaseClean = true;
                if (!g_assistPostAttached) {
                    releaseClean = !g_commandDispatch.IsBusy() && DetourSlot(entry, hook).Release();
                }
                if (!audioClean || !releaseClean) {
                    g_assistAudioDetachPending = true;
                    retry = true;
                }
            }
        }
        if (g_weaponCommandDetachPending) {
            if (weaponCommand != nullptr) {
                g_weaponCommandDetachPending = false;
            } else if (!DetachWeaponCommand(false)) {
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

}  // namespace funrounds::native::detail

extern "C" PLUGIN_API bool HasTargetAttackSupport() noexcept {
    try {
        return funrounds::native::detail::Resolve() != nullptr;
    } catch (...) {
        return false;
    }
}

extern "C" PLUGIN_API bool SetTargetAttackCallback(bool enabled, funrounds::native::detail::BlockAttack callback) noexcept {
    try {
        using namespace funrounds::native::detail;
        return enabled ? callback && attackPolicies.SetBlock(callback, AttachAttackFilter, DetachAttackFilterDeferred)
                       : attackPolicies.SetBlock(nullptr, AttachAttackFilter, DetachAttackFilterDeferred);
    } catch (...) {
        return false;
    }
}

extern "C" PLUGIN_API bool HasAttackInputFilterSupport() noexcept {
    return HasTargetAttackSupport();
}

extern "C" PLUGIN_API bool SetAttackInputFilterCallback(
    bool enabled, funrounds::native::detail::AttackInputFilter callback) noexcept {
    try {
        using namespace funrounds::native::detail;
        return enabled ? callback && attackPolicies.SetFilter(callback, AttachAttackFilter, DetachAttackFilterDeferred)
                       : attackPolicies.SetFilter(nullptr, AttachAttackFilter, DetachAttackFilterDeferred);
    } catch (...) {
        return false;
    }
}

extern "C" PLUGIN_API bool HasCommandAssistSupport() noexcept {
    try {
        return funrounds::native::detail::ResolveCommandAssistSupport();
    } catch (...) {
        return false;
    }
}

extern "C" PLUGIN_API bool SetCommandAssistCallback(
    bool enabled, funrounds::native::detail::CommandAssist callback) noexcept {
    try {
        using namespace funrounds::native::detail;
        const auto current = attackPolicies.Assist();
        if (!enabled) {
            if (callback && current && current != callback) return true;
            return DisableCommandAssist(true);
        }
        if (!callback) return false;
        if (current) return current == callback;

        const auto* previousEntry = entry;
        const auto previousHook = hook;
        const bool hadFireBullets = g_fireBulletsHookAttached;
        const bool hadCommandPost = g_assistPostAttached;
        const bool hadPendingDetach = g_assistAudioDetachPending;
        try {
            if (AttachAssistAudioHooks() && attackPolicies.SetAssist(callback, AttachAttackFilter, DetachAttackFilterDeferred)) {
                return true;
            }
        } catch (...) {
            // Roll back the partial registration below.
        }
        (void)DetachAssistAudioHooks(!hadFireBullets, !hadCommandPost, false);
        if (g_fireBulletsHookAttached || g_assistPostAttached) {
            g_assistAudioDetachPending = true;
            g_deferredDetachReady.store(true, std::memory_order_release);
        } else if (entry != previousEntry || hook != previousHook || hadPendingDetach) {
            if (g_commandDispatch.IsBusy() || !DetourSlot(entry, hook).Release()) {
                g_assistAudioDetachPending = true;
                g_deferredDetachReady.store(true, std::memory_order_release);
            }
        }
        return false;
    } catch (...) {
        return false;
    }
}

extern "C" PLUGIN_API bool SetNativeWeaponCommandCallback(bool enabled, funrounds::native::detail::WeaponCommand callback) noexcept {
    try {
        return enabled ? funrounds::native::detail::AttachWeaponCommand(callback) : funrounds::native::detail::DetachWeaponCommand(true);
    } catch (...) {
        return false;
    }
}
