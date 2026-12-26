// Copyright (C) 2026 Mai Ooizumi
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "player_faction.hpp"

#include <atomic>
#include <cstring>
#include <memory>

#include <entity2/entityinstance.h>
#include <plugin_export.h>

#include "detour_slot.hpp"
#include "engine.hpp"
#include "entity_handle.hpp"
#include "player_faction_policy.hpp"

namespace funrounds::native::detail {
namespace {

using Phase = polyhook::CallbackType;
using Type = polyhook::DataType;
using Result = polyhook::ResultType;

std::atomic<std::shared_ptr<const factions::Table>> g_table;
bool g_mapEnd{};

bool LivePawn(std::int32_t handle) noexcept {
    return EntityFromHandle(handle) && IsPlayerPawn(handle);
}

// Borrowed engine arguments already identify entities. EntPointerToEntHandle
// would walk the active entity list twice for every BOT candidate.
std::int32_t RefHandle(void* object) noexcept {
    const auto* entity = static_cast<CEntityInstance*>(object);
    return entity && entity->m_pEntity ? ToApiHandle(entity->GetRefEHandle().ToInt()) : -1;
}

// Both AttackerInfo_t constructors store world/player flags at 0/1 and
// the full entity handle at +4. The following player slot can outlive the pawn.
std::int32_t AttackerPawn(const std::uint8_t* info) noexcept {
    if (!info || info[0] || !info[1]) return -1;
    std::int32_t handle;
    std::memcpy(&handle, info + 4, sizeof(handle));
    return EntityFromHandle(handle) ? handle : -1;
}

enum class Predicate { Pawn, Attacker, Entity, CanTakeDamage };

template <Predicate predicate>
Result BeforeRelation(polyhook::HookHandle, polyhook::ParametersHandle args, std::int32_t,
                      polyhook::ReturnHandle ret, Phase) noexcept {
    try {
        const auto table = g_table.load(std::memory_order_acquire);
        if (!table || !args || !ret) return Result::Ignored;
        constexpr bool rules = predicate == Predicate::CanTakeDamage;
        const auto first = RefHandle(polyhook::GetArgumentPointer(args, rules ? 1 : 0));
        auto* other = polyhook::GetArgumentPointer(args, rules ? 2 : 1);
        std::int32_t second;
        if constexpr (predicate == Predicate::Attacker) {
            second = AttackerPawn(static_cast<const std::uint8_t*>(other));
        } else {
            second = RefHandle(other);
#if defined(__linux__)
            if constexpr (predicate == Predicate::Entity) {
                if (IsPlayerController(second)) {
                    const auto slot = s2sdk::EntHandleToEntIndex(second) - 1;
                    if (slot < 0 || slot >= s2sdk::GetMaxClients() || !s2sdk::IsClientInGame(slot)) {
                        return Result::Ignored;
                    }
                    second = RefHandle(s2sdk::GetClientPawn(slot));
                }
            }
#endif
        }
        const auto enemy = factions::Enemy(*table, first, second);
        if (!enemy) return Result::Ignored;
        if constexpr (rules) {
            // The damage gate repeats the team test independently of IsOtherEnemy.
            // Leave PlayerRelationship itself native: PlayerCanHearChat also uses it.
            if (first == second || !IsPlayerPawn(first) || !IsPlayerPawn(second)) return Result::Ignored;
        } else if constexpr (predicate == Predicate::Entity) {
            if (!IsPlayerPawn(second)) return Result::Ignored;
        }
        polyhook::SetReturnBool(ret, *enemy);
        return Result::Supercede;
    } catch (...) {
        return Result::Ignored;
    }
}

struct Hook {
    SignatureKey key;
    polyhook::CallbackHandler callback;
    std::size_t parameters;
    void* entry{};
    polyhook::HookHandle handle{};
    bool attempted{};

    bool Install() {
        auto* target = ProbeSignature(key);
        DetourSlot slot(entry, handle, &attempted);
        return slot.Acquire(target, [&] {
            plg::vector<Type> args(parameters, Type::Pointer);
            return polyhook::HookDetour(target, Type::Bool, args, -1, key.name().data());
        }) && slot.Add(Phase::Pre, callback);
    }

    bool Remove() noexcept {
        try {
            DetourSlot slot(entry, handle, &attempted);
            return slot.Remove(Phase::Pre, callback) && slot.Release();
        } catch (...) {
            return false;
        }
    }
};

Hook g_hooks[]{
    {SignatureKey{"CCSPlayerPawn::IsOtherEnemy"}, BeforeRelation<Predicate::Pawn>, 2},
    {SignatureKey{"CCSPlayerPawn::IsOtherEnemyAttackerInfo"}, BeforeRelation<Predicate::Attacker>, 2},
#if defined(__linux__)
    // The index overload forwards here. Only Windows then calls the pawn overload.
    {SignatureKey{"CCSPlayerPawn::IsOtherEnemyEntity"}, BeforeRelation<Predicate::Entity>, 2},
#endif
    {SignatureKey{"CCSGameRules::FPlayerCanTakeDamage"}, BeforeRelation<Predicate::CanTakeDamage>, 3},
};

bool Resolve() {
    if (!EnsureEngine() || !__s2sdk_OnMapEnd_Register || !__s2sdk_OnMapEnd_Unregister ||
#if defined(__linux__)
        !__s2sdk_EntHandleToEntIndex || !__s2sdk_GetMaxClients || !__s2sdk_IsClientInGame || !__s2sdk_GetClientPawn ||
#endif
        !__polyhook_HookDetour || !__polyhook_FindDetour || !__polyhook_AddCallback ||
        !__polyhook_IsCallbackRegistered || !__polyhook_RemoveCallback || !__polyhook_AreCallbacksRegistered ||
        !__polyhook_UnhookDetour || !__polyhook_GetArgumentPointer || !__polyhook_SetReturnBool) return false;
    for (const auto& hook : g_hooks) {
        if (!ProbeSignature(hook.key)) return false;
    }
    return true;
}

bool Reset() noexcept {
    g_table.store(nullptr, std::memory_order_release);
    bool clean = true;
    for (auto& hook : g_hooks) {
        if (!hook.Remove()) clean = false;
    }
    return clean;
}

void MapEnd() noexcept {
    // Don't unregister the SDK listener from its own dispatch.
    if (!Reset() && __s2sdk_PrintToServer) {
        s2sdk::PrintToServer("[Imomoe NativeBase] faction hook cleanup failed at map end");
    }
}

bool Attach() {
    try {
        for (auto& hook : g_hooks) {
            if (!hook.Install()) return false;
        }
        if (!g_mapEnd) {
            g_mapEnd = true;
            s2sdk::OnMapEnd_Register(MapEnd);
        }
        return true;
    } catch (...) {
        return false;
    }
}

} // namespace

bool ShutdownPlayerFactions() noexcept {
    const bool clean = Reset();
    if (g_mapEnd) {
        try {
            s2sdk::OnMapEnd_Unregister(MapEnd);
            g_mapEnd = false;
        } catch (...) {
            return false;
        }
    }
    return clean;
}

} // namespace funrounds::native::detail

extern "C" PLUGIN_API bool HasPlayerFactionRelationSupport() noexcept {
    try {
        return funrounds::native::detail::Resolve();
    } catch (...) {
        return false;
    }
}

extern "C" PLUGIN_API bool SetPlayerFactionTable(const plg::vector<std::int32_t>& pawnHandles,
                                                const plg::vector<std::int32_t>& factions) noexcept {
    using namespace funrounds::native::detail;
    try {
        auto next = funrounds::native::factions::Build(pawnHandles, factions, LivePawn);
        if (!next) return false;
        if (next->empty()) return ShutdownPlayerFactions();
        auto snapshot = std::make_shared<const funrounds::native::factions::Table>(std::move(*next));
        if (!g_table.load() && (!Resolve() || !Attach())) {
            (void)ShutdownPlayerFactions();
            return false;
        }
        g_table.store(std::move(snapshot), std::memory_order_release);
        return true;
    } catch (...) {
        return false;
    }
}

extern "C" PLUGIN_API bool ClearPlayerFactionTable() noexcept {
    return funrounds::native::detail::ShutdownPlayerFactions();
}
