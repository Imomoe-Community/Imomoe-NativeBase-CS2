// Copyright (C) 2026 Mai Ooizumi
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "private_volume.hpp"

#include <algorithm>
#include <cstdint>
#include <mutex>
#include <thread>
#include <vector>

#include <edict.h>
#include <eiface.h>
#include <entity2/entityidentity.h>
#include <entity2/entityinstance.h>
#include <entitytypes.h>
#include <interfaces/interfaces.h>
#include <iserver.h>
#include <iservernetworkable.h>
#include <network_connection.pb.h>
#include <polyhook/polyhook.hpp>

#include <plugin_export.h>

#include "engine.hpp"

namespace funrounds::native::detail {
namespace {

using enum polyhook::CallbackType;
using enum polyhook::ResultType;

struct Volume {
    std::int32_t handle;
    std::int32_t slot;
    std::int32_t controller;
    std::int32_t pawn;
    bool retired{};
};

std::mutex g_volumesMutex;
std::vector<Volume> g_volumes;
std::thread::id g_gameThread;
polyhook::HookHandle g_transmitHook{};
polyhook::HookHandle g_mapEndHook{};
INetworkServerService* g_networkService{};
using FinishSnapshotPreparation = void (*)(void*);
FinishSnapshotPreparation g_finishSnapshotPreparation{};

void DropDeletedVolumes() {
    std::erase_if(g_volumes, [](const Volume& v) { return !s2sdk::IsValidEntHandle(v.handle); });
}

bool IsOwner(const Volume& v, std::int32_t slot) noexcept {
    try {
        if (slot < 0 || slot != v.slot ||
            (g_gameThread != std::this_thread::get_id() && !g_networkService->ThreadInPrimaryOrSecondaryMainThread()) ||
            !s2sdk::IsClientInGame(slot) || s2sdk::PlayerSlotToEntHandle(slot) != v.controller) {
            return false;
        }
        auto* pawn = s2sdk::GetClientPawn(slot);
        return pawn != nullptr && HandleFromEntity(pawn) == v.pawn && EntityFromHandle(v.pawn) == pawn &&
               s2sdk::GetEntityClassname(v.pawn) == "player" &&
               s2sdk::GetEntSchema2(pawn, "CBaseEntity", "m_lifeState", 0) == 0 &&
               s2sdk::GetEntSchemaEnt2(pawn, "CBasePlayerPawn", "m_hController", 0) == v.controller;
    } catch (...) {
        return false;
    }
}

polyhook::ResultType FilterTransmit(polyhook::HookHandle, polyhook::ParametersHandle params,
                                   std::int32_t, polyhook::ReturnHandle, polyhook::CallbackType) noexcept {
    if (!params) {
        return Ignored;
    }
    try {
        const std::lock_guard lock(g_volumesMutex);
        if (g_volumes.empty()) {
            return Ignored;
        }
        DropDeletedVolumes();
        auto** recipients = polyhook::GetArgument<CCheckTransmitInfo**>(params, 1);
        const auto count = polyhook::GetArgument<std::int32_t>(params, 2);
        if (!recipients || count <= 0) {
            return Ignored;
        }
        for (const auto& v : g_volumes) {
            auto* entity = static_cast<CEntityInstance*>(EntityFromHandle(v.handle));
            if (!entity || HandleFromEntity(entity) != v.handle || !entity->m_pEntity) {
                continue;
            }
            const int entIndex = entity->GetEntityIndex().Get();
            if (entIndex < 0 || entIndex >= MAX_EDICTS) {
                continue;
            }
            for (std::int32_t i = 0; i < count; ++i) {
                auto* info = recipients[i];
                if (!info) {
                    continue;
                }
                const auto slot = info->m_nPlayerSlot.Get();
                if (!IsOwner(v, slot)) {
                    if (info->m_pTransmitEntity) info->m_pTransmitEntity->Clear(entIndex);
                    if (info->m_pTransmitAlways) info->m_pTransmitAlways->Clear(entIndex);
                    if (info->m_pTransmitOutOfPVS) info->m_pTransmitOutOfPVS->Clear(entIndex);
                    if (info->m_pNonTransmitEntity) info->m_pNonTransmitEntity->Set(entIndex);
                }
            }
        }
    } catch (...) {
        // CheckTransmit runs inside the engine snapshot loop; never unwind across it.
    }
    return Ignored;
}

polyhook::ResultType ClearOldWorld(polyhook::HookHandle, polyhook::ParametersHandle params,
                                  std::int32_t, polyhook::ReturnHandle, polyhook::CallbackType) noexcept {
    if (!params) {
        return Ignored;
    }
    try {
        const auto reason = polyhook::GetArgument<std::int32_t>(params, 1);
        if (reason == NETWORK_DISCONNECT_LOOPDEACTIVATE || reason == NETWORK_DISCONNECT_EXITING) {
            const std::lock_guard lock(g_volumesMutex);
            g_volumes.clear();
        }
    } catch (...) {
    }
    return Ignored;
}

bool RemovePost(polyhook::HookHandle& hook, polyhook::CallbackHandler callback) {
    if (hook == nullptr) {
        return true;
    }
    if (polyhook::IsCallbackRegistered(hook, Post, callback)) {
        (void)polyhook::RemoveCallback(hook, Post, callback);
        if (polyhook::IsCallbackRegistered(hook, Post, callback)) {
            return false;
        }
    }
    hook = nullptr;
    return true;
}

bool EnsureFilters() {
    if (g_transmitHook && g_mapEndHook &&
        polyhook::IsCallbackRegistered(g_transmitHook, Post, FilterTransmit) &&
        polyhook::IsCallbackRegistered(g_mapEndHook, Post, ClearOldWorld)) {
        return true;
    }
    if (!__polyhook_FindVirtual2 || !__polyhook_AddCallback || !__polyhook_RemoveCallback ||
        !__polyhook_IsCallbackRegistered || !__polyhook_GetArgumentPointer || !__polyhook_GetArgumentInt32 ||
        !__s2sdk_QueryInterface || !__s2sdk_GetSchemaOffset ||
        !__s2sdk_IsValidEntHandle || !__s2sdk_GetEntityClassname || !__s2sdk_IsClientInGame ||
        !__s2sdk_PlayerSlotToEntHandle || !__s2sdk_GetClientPawn ||
        !__s2sdk_EntHandleToEntPointer || !__s2sdk_EntPointerToEntHandle || !__s2sdk_RemoveEntity ||
        !__s2sdk_GetEntSchema2 || !__s2sdk_GetEntSchemaEnt2 || !__s2sdk_SetEntSchema2) {
        return false;
    }
    if (s2sdk::GetSchemaOffset("CEntityInstance", "m_pEntity") < 0 ||
        s2sdk::GetSchemaOffset("CEntityIdentity", "m_flags") < 0) {
        return false;
    }
    // Join S2SDK's existing hooks; NativeBase owns only its own callbacks.
    auto checkTransmit = &ISource2GameEntities::CheckTransmit;
    auto disconnect = &INetworkServerService::DisconnectGameNow;
    auto* entities = s2sdk::QueryInterface("server", INTERFACEVERSION_SERVERGAMEENTS);
    auto* network = static_cast<INetworkServerService*>(
        s2sdk::QueryInterface("engine2", NETWORKSERVERSERVICE_INTERFACE_VERSION));
    if (!entities || !network) {
        return false;
    }
    if (!EnsureEngine()) {
        return false;
    }
    g_finishSnapshotPreparation = reinterpret_cast<FinishSnapshotPreparation>(
        ProbeSignature(SignatureKey{"CNetworkServerService::FinishSnapshotPreparation"}));
    if (!g_finishSnapshotPreparation) {
        return false;
    }
    g_networkService = network;
    g_transmitHook = polyhook::FindVirtual2(entities, reinterpret_cast<void*&>(checkTransmit));
    g_mapEndHook = polyhook::FindVirtual2(network, reinterpret_cast<void*&>(disconnect));
    if (g_transmitHook && g_mapEndHook) {
        (void)polyhook::AddCallback(g_transmitHook, Post, FilterTransmit);
        (void)polyhook::AddCallback(g_mapEndHook, Post, ClearOldWorld);
        if (polyhook::IsCallbackRegistered(g_transmitHook, Post, FilterTransmit) &&
            polyhook::IsCallbackRegistered(g_mapEndHook, Post, ClearOldWorld)) {
            const std::lock_guard lock(g_volumesMutex);
            g_gameThread = std::this_thread::get_id();
            return true;
        }
    }
    // A half-installed callback can already be present in a worker snapshot.
    g_finishSnapshotPreparation(g_networkService);
    (void)RemovePost(g_transmitHook, FilterTransmit);
    (void)RemovePost(g_mapEndHook, ClearOldWorld);
    return false;
}

bool SetRecipient(Volume v) {
    if (!EnsureFilters()) {
        return false;
    }
    const std::lock_guard lock(g_volumesMutex);
    DropDeletedVolumes();
    auto existing = std::ranges::find(g_volumes, v.handle, &Volume::handle);
    if (existing != g_volumes.end()) {
        if (existing->retired) {
            return false;
        }
        *existing = v;
        return true;
    }
    // Insert before DispatchSpawn, with everyone denied.
    if (v.slot != -1 || !s2sdk::IsValidEntHandle(v.handle) ||
        s2sdk::GetEntityClassname(v.handle) != "post_processing_volume") {
        return false;
    }
    g_volumes.push_back(v);
    return true;
}

void RetireVolume(std::int32_t handle) {
    {
        const std::lock_guard lock(g_volumesMutex);
        auto v = std::ranges::find(g_volumes, handle, &Volume::handle);
        if (v == g_volumes.end() || v->retired) {
            return;
        }
        v->slot = -1;
        v->retired = true;
    }
    // Remove may re-enter CheckTransmit. Publish the deny rule without holding
    // the lock across the engine call, and leave it installed until deletion.
    auto* entity = EntityFromHandle(handle);
    if (!entity) return;
    const auto identity = s2sdk::GetEntSchema2(entity, "CEntityInstance", "m_pEntity", 0);
    if (identity != 0 && (s2sdk::GetEntSchema2(
            reinterpret_cast<void*>(identity), "CEntityIdentity", "m_flags", 0) & EF_MARKED_FOR_DELETE) != 0) return;
    s2sdk::RemoveEntity(handle);
}

bool MakeInert(std::int32_t handle) {
    auto* entity = EntityFromHandle(handle);
    if (!entity) return true;
    // On whole-manager reload the next world snapshot may outlive NativeBase.
    // The volume is brushless and has no post-processing resource. With both
    // flags off it can neither become the default master nor supply exposure.
    const plg::string type("CPostProcessingVolume");
    const plg::string master("m_bMaster");
    const plg::string exposure("m_bExposureControl");
    s2sdk::SetEntSchema2(entity, type, master, 0, true, 0);
    s2sdk::SetEntSchema2(entity, type, exposure, 0, true, 0);
    return s2sdk::GetEntSchema2(entity, type, master, 0) == 0 &&
           s2sdk::GetEntSchema2(entity, type, exposure, 0) == 0;
}

} // namespace

bool ShutdownPrivateVolumes() noexcept {
    if (g_transmitHook == nullptr && g_mapEndHook == nullptr) {
        return true;
    }
    // Launcher ends the manager on the simulation thread. The engine's
    // Finish callback joins any older Prepare Client Updates job before
    // PolyHook can discard our callback. No later game tick is needed.
    g_finishSnapshotPreparation(g_networkService);
    bool volumesInert = true;
    try {
        std::vector<Volume> volumes;
        {
            const std::lock_guard lock(g_volumesMutex);
            volumes = g_volumes;
        }
        for (const auto& v : volumes) {
            RetireVolume(v.handle);
            volumesInert &= MakeInert(v.handle);
        }
    } catch (...) {
        volumesInert = false;
    }
    const bool transmitClean = RemovePost(g_transmitHook, FilterTransmit);
    const bool mapEndClean = RemovePost(g_mapEndHook, ClearOldWorld);
    if (transmitClean && mapEndClean) {
        const std::lock_guard lock(g_volumesMutex);
        g_volumes.clear();
        g_networkService = nullptr;
        g_finishSnapshotPreparation = nullptr;
    }
    return volumesInert && transmitClean && mapEndClean;
}

} // namespace funrounds::native::detail

extern "C" PLUGIN_API bool SetPrivateVolumeRecipient(
    std::int32_t handle, std::int32_t slot, std::int32_t controllerHandle, std::int32_t pawnHandle) {
    try {
        return funrounds::native::detail::SetRecipient({handle, slot, controllerHandle, pawnHandle});
    } catch (...) {
        return false;
    }
}

extern "C" PLUGIN_API void RetirePrivateVolume(std::int32_t handle) {
    try {
        funrounds::native::detail::RetireVolume(handle);
    } catch (...) {
    }
}
