// Copyright (C) 2026 Mai Ooizumi
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "target_attack.hpp"

#include <cstdint>
#include <cstring>
#include <thread>
#include <cstrike15/usercmd.h>
#include <entity2/entityinstance.h>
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
constexpr auto kRunCommand = SignatureKey{"FunRounds::RunPlayerCommand"};

void* entry{};
polyhook::HookHandle hook{};
AttackPolicies attackPolicies;
WeaponCommand weaponCommand{};
std::thread::id gameThread{};
SchemaField chain{};
SchemaField pawnController{};
int currentCommandOffset{-1};
struct CommandIdentity {
    std::int32_t pawn{-1};
    std::int32_t slot{-1};
};
thread_local CommandIdentity currentWeaponCommand;

void* Resolve() {
    if (!(EnsureEngine() && __polyhook_HookDetour && __polyhook_FindDetour &&
        __polyhook_AddCallback && __polyhook_RemoveCallback && __polyhook_IsCallbackRegistered &&
        __polyhook_AreCallbacksRegistered && __polyhook_UnhookDetour && __polyhook_GetArgumentPointer &&
        ResolvePlayerPawnComponentChain(chain))) return nullptr;
    return ProbeSignature(kRunCommand);
}

Result FilterAttack(polyhook::HookHandle, polyhook::ParametersHandle args, std::int32_t,
                    polyhook::ReturnHandle, Phase) noexcept {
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
            float pitch = cmd->base().has_viewangles() ? cmd->base().viewangles().x() : 0.0f;
            float yaw = cmd->base().has_viewangles() ? cmd->base().viewangles().y() : 0.0f;
            std::uint64_t injectButtons = 0;
            std::uint64_t clearButtons = 0;
            const auto flags = assist(handle, raw, mask, pitch, yaw, injectButtons, clearButtons);
            if ((flags & kAssistApplyButtons) != 0 && (injectButtons != 0 || clearButtons != 0)) {
                ApplyAssistButtons(*cmd, injectButtons, clearButtons, mask, IN_ATTACK, IN_ATTACK2);
            }
            if ((flags & kAssistApplyAngles) != 0) {
                ApplyAssistAngles(*cmd, pitch, yaw, (flags & kAssistMovementFix) != 0);
            }
            if (mask != 0 && (flags & kAssistApplyButtons) != 0) {
                StripAttackButtons(*cmd, mask, IN_ATTACK, IN_ATTACK2);
            }
        }
    } catch (...) {
        // A command callback cannot unwind through the engine.
    }
    return Result::Ignored;
}

Result DispatchWeaponCommand(polyhook::HookHandle, polyhook::ParametersHandle args, std::int32_t,
                             polyhook::ReturnHandle, Phase) noexcept {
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

bool DetachAttackFilter() {
    DetourSlot slot(entry, hook);
    return slot.Remove(Phase::Pre, FilterAttack) && slot.Release();
}

bool AttachAttackFilter() {
    if (!AcquireCommandHook(Resolve())) return false;
    if (!DetourSlot(entry, hook).Add(Phase::Pre, FilterAttack)) {
        (void)DetachAttackFilter();
        return false;
    }
    gameThread = std::this_thread::get_id();
    return true;
}

bool AttachWeaponCommand(WeaponCommand callback) {
    if (!callback) return false;
    if (weaponCommand) return weaponCommand == callback;
    if (!HasNativeWeaponCommand() || !AcquireCommandHook(Resolve())) return false;
    if (!DetourSlot(entry, hook).Add(Phase::Post, DispatchWeaponCommand)) {
        (void)ShutdownNativeWeaponCommand();
        return false;
    }
    gameThread = std::this_thread::get_id();
    weaponCommand = callback;
    return true;
}

}  // namespace

bool ShutdownTargetAttack() noexcept {
    try {
        return attackPolicies.SetBlock(nullptr, AttachAttackFilter, DetachAttackFilter);
    } catch (...) {
        return false;
    }
}

bool ShutdownAttackInputFilter() noexcept {
    try {
        return attackPolicies.SetFilter(nullptr, AttachAttackFilter, DetachAttackFilter);
    } catch (...) {
        return false;
    }
}

bool ShutdownCommandAssist() noexcept {
    try {
        return attackPolicies.SetAssist(nullptr, AttachAttackFilter, DetachAttackFilter);
    } catch (...) {
        return false;
    }
}

bool HasNativeWeaponCommand() noexcept {
    try {
        if (currentCommandOffset > 0) return true;
        if (!Resolve() || !ResolveSchemaField("CBasePlayerPawn", "m_hController", sizeof(std::uint32_t), pawnController))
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
    try {
        weaponCommand = nullptr;
        DetourSlot slot(entry, hook);
        return slot.Remove(Phase::Post, DispatchWeaponCommand) && slot.Release();
    } catch (...) {
        return false;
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
        return enabled ? callback && attackPolicies.SetBlock(callback, AttachAttackFilter, DetachAttackFilter)
                       : ShutdownTargetAttack();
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
        return enabled ? callback && attackPolicies.SetFilter(callback, AttachAttackFilter, DetachAttackFilter)
                       : ShutdownAttackInputFilter();
    } catch (...) {
        return false;
    }
}

extern "C" PLUGIN_API bool HasCommandAssistSupport() noexcept {
    return HasTargetAttackSupport();
}

extern "C" PLUGIN_API bool SetCommandAssistCallback(
    bool enabled, funrounds::native::detail::CommandAssist callback) noexcept {
    try {
        using namespace funrounds::native::detail;
        return enabled ? callback && attackPolicies.SetAssist(callback, AttachAttackFilter, DetachAttackFilter)
                       : ShutdownCommandAssist();
    } catch (...) {
        return false;
    }
}

extern "C" PLUGIN_API bool SetNativeWeaponCommandCallback(bool enabled, funrounds::native::detail::WeaponCommand callback) noexcept {
    try {
        return enabled ? funrounds::native::detail::AttachWeaponCommand(callback) : funrounds::native::detail::ShutdownNativeWeaponCommand();
    } catch (...) {
        return false;
    }
}
