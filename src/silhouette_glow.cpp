// Copyright (C) 2026 Mai Ooizumi
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "silhouette_glow.hpp"

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <format>
#include <mutex>
#include <thread>
#include <vector>

#include <edict.h>
#include <eiface.h>
#include <entity2/entityclass.h>
#include <entity2/entityidentity.h>
#include <entity2/entityinstance.h>
#include <entitytypes.h>
#include <iserver.h>
#include <iservernetworkable.h>
#include <network_connection.pb.h>
#include <polyhook/polyhook.hpp>

#include <plugin_export.h>

#include "engine.hpp"
#include "silhouette_glow_policy.hpp"

namespace funrounds::native::detail {
namespace {

using polyhook::CallbackType;
using polyhook::ResultType;
using silhouette_glow::EvaluateViewerTransmit;
using silhouette_glow::GlowConfig;
using silhouette_glow::TransmitDecision;
using silhouette_glow::ValidateGlowConfig;
using silhouette_glow::ViewerTransmitTable;

struct GlowSchema {
    SchemaField mGlow{};
    SchemaField fGlowColor{};
    SchemaField iGlowType{};
    SchemaField iGlowTeam{};
    SchemaField nGlowRange{};
    SchemaField nGlowRangeMin{};
    SchemaField glowColorOverride{};
    SchemaField bFlashing{};
    SchemaField bGlowing{};
    bool resolved{};
};

GlowSchema g_glowSchema;

std::mutex g_transmitMutex;
ViewerTransmitTable g_table;
std::thread::id g_gameThread;
void* g_network{};
ISource2GameEntities* g_gameEntities{};
void (*g_finishSnapshots)(void*){};
std::uint32_t (*g_setTransmitState)(void*, std::uint32_t){};
int g_transmitComponentOffset{-1};
int g_transmitOwnersOffset{-1};
bool g_transmitListening{};
bool g_deletedListening{};
bool g_mapHookAttached{};

bool ResolveGlowSchema() noexcept {
    if (g_glowSchema.resolved) {
        return true;
    }
    if (!EnsureEngine() || !__s2sdk_ChangeEntityState2) {
        return false;
    }
    GlowSchema resolved;
    if (!ResolveSchemaField("CBaseModelEntity", "m_Glow", 0, resolved.mGlow) ||
        resolved.mGlow.offset <= 0 || resolved.mGlow.size == 0) {
        return false;
    }
    auto checkMember = [&](const char* name, std::size_t expectedSize, SchemaField& out) {
        return ResolveSchemaField("CGlowProperty", name, expectedSize, out) &&
               out.offset >= 0 &&
               static_cast<std::size_t>(out.offset) + out.size <= resolved.mGlow.size;
    };
    if (!checkMember("m_fGlowColor", 3 * sizeof(float), resolved.fGlowColor) ||
        !checkMember("m_iGlowType", sizeof(std::int32_t), resolved.iGlowType) ||
        !checkMember("m_iGlowTeam", sizeof(std::int32_t), resolved.iGlowTeam) ||
        !checkMember("m_nGlowRange", sizeof(std::int32_t), resolved.nGlowRange) ||
        !checkMember("m_nGlowRangeMin", sizeof(std::int32_t), resolved.nGlowRangeMin) ||
        !checkMember("m_glowColorOverride", sizeof(std::uint32_t), resolved.glowColorOverride) ||
        !checkMember("m_bFlashing", sizeof(bool), resolved.bFlashing) ||
        !checkMember("m_bGlowing", sizeof(bool), resolved.bGlowing)) {
        return false;
    }
    resolved.resolved = true;
    g_glowSchema = resolved;
    return true;
}

template <typename T>
void WriteSchemaMember(std::byte* base, const SchemaField& field, const T& value) noexcept {
    static_assert(std::is_trivially_copyable_v<T>);
    std::memcpy(base + field.offset, &value, sizeof(T));
}

bool TransmitPrerequisitesReady() noexcept {
    if (!EnsureEngine() || !__s2sdk_QueryInterface ||
        !__s2sdk_OnEntityDeleted_Register || !__s2sdk_OnEntityDeleted_Unregister ||
        !__polyhook_FindVirtual2 || !__polyhook_AddCallback || !__polyhook_RemoveCallback ||
        !__polyhook_IsCallbackRegistered || !__polyhook_GetArgumentInt32 ||
        !__polyhook_GetArgumentPointer) {
        return false;
    }
    g_finishSnapshots = reinterpret_cast<decltype(g_finishSnapshots)>(
        ProbeSignature(SignatureKey{"CNetworkServerService::FinishSnapshotPreparation"}));
    g_setTransmitState = reinterpret_cast<decltype(g_setTransmitState)>(
        ProbeSignature(SignatureKey{"CNetworkTransmitComponent::SetTransmitState"}));
    g_transmitComponentOffset = ProbeOffset(OffsetKey{"CBaseEntity::m_NetworkTransmitComponent"});
    g_transmitOwnersOffset = ProbeOffset(OffsetKey{"CNetworkTransmitComponent::m_nTransmitStateOwnedCounter"});
    SchemaField field{};
    if (!g_finishSnapshots || !g_setTransmitState ||
        !ResolveSchemaField("CBaseEntity", "m_NetworkTransmitComponent", 0, field) ||
        field.offset != g_transmitComponentOffset ||
        !ResolveSchemaField("CNetworkTransmitComponent", "m_nTransmitStateOwnedCounter", sizeof(std::uint8_t), field) ||
        field.offset != g_transmitOwnersOffset) {
        return false;
    }
    g_network = s2sdk::QueryInterface("engine2", NETWORKSERVERSERVICE_INTERFACE_VERSION);
    g_gameEntities = static_cast<ISource2GameEntities*>(
        s2sdk::QueryInterface("server", INTERFACEVERSION_SERVERGAMEENTS));
    if (!g_network || !g_gameEntities) {
        return false;
    }
    auto mapEnd = &INetworkServerService::DisconnectGameNow;
    auto checkTransmit = &ISource2GameEntities::CheckTransmit;
    return polyhook::FindVirtual2(g_network, reinterpret_cast<void*&>(mapEnd)) != nullptr &&
           polyhook::FindVirtual2(g_gameEntities, reinterpret_cast<void*&>(checkTransmit)) != nullptr;
}

ResultType FilterTransmit(polyhook::HookHandle, polyhook::ParametersHandle params, int,
                          polyhook::ReturnHandle, CallbackType) noexcept {
    if (!params) {
        return ResultType::Ignored;
    }
    try {
        const std::lock_guard lock(g_transmitMutex);
        if (g_table.Empty()) {
            return ResultType::Ignored;
        }
        auto** infoList = polyhook::GetArgument<CCheckTransmitInfo**>(params, 1);
        const auto infoCount = polyhook::GetArgument<std::int32_t>(params, 2);
        auto* unionTransmitEdicts = polyhook::GetArgument<CBitVec<MAX_EDICTS>*>(params, 3);
        const auto* entityIndices = polyhook::GetArgument<const std::uint16_t*>(params, 6);
        const auto entityIndexCount = polyhook::GetArgument<std::int32_t>(params, 7);
        if (!infoList || infoCount <= 0) {
            return ResultType::Ignored;
        }
        const auto indexCount = entityIndexCount > 0 ? static_cast<std::size_t>(entityIndexCount) : 0u;

        for (const auto& rule : g_table.Rules()) {
            auto* entity = static_cast<CEntityInstance*>(EntityFromHandle(rule.entity));
            if (!entity || HandleFromEntity(entity) != rule.entity) {
                continue;
            }
            const int entIndex = entity->GetEntityIndex().Get();
            if (entIndex < 0 || entIndex >= MAX_EDICTS) {
                continue;
            }
            const bool deleting = entity->m_pEntity && (entity->m_pEntity->m_flags & EF_MARKED_FOR_DELETE) != 0;
            const bool hasServerClass =
                !deleting && entity->m_pEntity && entity->m_pEntity->m_pClass &&
                entity->m_pEntity->m_pClass->m_pServerClass != nullptr;
            const bool canForceCrossPvs =
                hasServerClass && unionTransmitEdicts != nullptr &&
                silhouette_glow::CanForceCrossPvsEntity(
                    unionTransmitEdicts->IsBitSet(entIndex), entityIndices, indexCount, entIndex);

            for (std::int32_t i = 0; i < infoCount; ++i) {
                auto* info = infoList[i];
                if (!info) {
                    continue;
                }
                const int slot = info->m_nPlayerSlot.Get();
                switch (deleting ? TransmitDecision::Deny : EvaluateViewerTransmit(rule, slot)) {
                case TransmitDecision::Deny:
                    if (info->m_pTransmitEntity) {
                        info->m_pTransmitEntity->Clear(entIndex);
                    }
                    if (info->m_pTransmitAlways) {
                        info->m_pTransmitAlways->Clear(entIndex);
                    }
                    if (info->m_pTransmitOutOfPVS) {
                        info->m_pTransmitOutOfPVS->Clear(entIndex);
                    }
                    if (info->m_pNonTransmitEntity) {
                        info->m_pNonTransmitEntity->Set(entIndex);
                    }
                    break;
                case TransmitDecision::AllowForceCrossPvs:
                    if (canForceCrossPvs) {
                        if (info->m_pTransmitEntity) {
                            info->m_pTransmitEntity->Set(entIndex);
                        }
                        if (info->m_pNonTransmitEntity) {
                            info->m_pNonTransmitEntity->Clear(entIndex);
                        }
                        // Ensure engine2 PackEntities packs out-of-PVS entities forced here.
                        unionTransmitEdicts->Set(entIndex);
                    }
                    break;
                case TransmitDecision::AllowDefaultPvs:
                    break;
                }
            }
        }
    } catch (...) {
        // CheckTransmit runs inside the engine snapshot loop; never unwind across it.
    }
    return ResultType::Ignored;
}

void EntityDeleted(std::int32_t entity) noexcept {
    try {
        const std::lock_guard lock(g_transmitMutex);
        (void)g_table.EraseDeleted(entity);
    } catch (...) {
    }
}

ResultType BeforeMapEnd(polyhook::HookHandle, polyhook::ParametersHandle params, int,
                        polyhook::ReturnHandle, CallbackType) noexcept {
    if (!params) {
        return ResultType::Ignored;
    }
    try {
        const auto reason = polyhook::GetArgument<std::int32_t>(params, 1);
        if (reason == NETWORK_DISCONNECT_LOOPDEACTIVATE || reason == NETWORK_DISCONNECT_EXITING) {
            const std::lock_guard lock(g_transmitMutex);
            g_table.ClearAll();
        }
    } catch (...) {
    }
    return ResultType::Ignored;
}

bool DetachMapHook() noexcept {
    if (!g_mapHookAttached) {
        return true;
    }
    if (!g_network || !__polyhook_FindVirtual2 || !__polyhook_IsCallbackRegistered || !__polyhook_RemoveCallback) {
        return false;
    }
    auto mapEnd = &INetworkServerService::DisconnectGameNow;
    const auto hook = polyhook::FindVirtual2(g_network, reinterpret_cast<void*&>(mapEnd));
    if (hook && polyhook::IsCallbackRegistered(hook, CallbackType::Pre, BeforeMapEnd)) {
        (void)polyhook::RemoveCallback(hook, CallbackType::Pre, BeforeMapEnd);
        if (polyhook::IsCallbackRegistered(hook, CallbackType::Pre, BeforeMapEnd)) {
            return false;
        }
    }
    g_mapHookAttached = false;
    return true;
}

bool DetachTransmitHook() noexcept {
    if (!g_transmitListening) {
        return true;
    }
    if (!g_gameEntities || !__polyhook_FindVirtual2 || !__polyhook_IsCallbackRegistered || !__polyhook_RemoveCallback) {
        return false;
    }
    auto checkTransmit = &ISource2GameEntities::CheckTransmit;
    const auto hook = polyhook::FindVirtual2(g_gameEntities, reinterpret_cast<void*&>(checkTransmit));
    if (hook && polyhook::IsCallbackRegistered(hook, CallbackType::Post, FilterTransmit)) {
        (void)polyhook::RemoveCallback(hook, CallbackType::Post, FilterTransmit);
        if (polyhook::IsCallbackRegistered(hook, CallbackType::Post, FilterTransmit)) {
            return false;
        }
    }
    g_transmitListening = false;
    return true;
}

bool EnsureTransmitHooks() {
    if (g_transmitListening && g_deletedListening && g_mapHookAttached) {
        return true;
    }
    if (!TransmitPrerequisitesReady()) {
        return false;
    }
    g_gameThread = std::this_thread::get_id();
    if (!g_mapHookAttached) {
        auto mapEnd = &INetworkServerService::DisconnectGameNow;
        const auto mapHook = polyhook::FindVirtual2(g_network, reinterpret_cast<void*&>(mapEnd));
        if (!mapHook || !polyhook::AddCallback(mapHook, CallbackType::Pre, BeforeMapEnd)) {
            return false;
        }
        g_mapHookAttached = true;
    }
    if (!g_transmitListening) {
        auto checkTransmit = &ISource2GameEntities::CheckTransmit;
        const auto transmitHook = polyhook::FindVirtual2(g_gameEntities, reinterpret_cast<void*&>(checkTransmit));
        if (!transmitHook || !polyhook::AddCallback(transmitHook, CallbackType::Post, FilterTransmit)) {
            return false;
        }
        g_transmitListening = true;
    }
    if (!g_deletedListening) {
        s2sdk::OnEntityDeleted_Register(EntityDeleted);
        g_deletedListening = true;
    }
    return true;
}

bool DisableRetiringEntityTransmit(std::int32_t handle) {
    auto* entity = static_cast<std::byte*>(EntityFromHandle(handle));
    if (!entity) {
        return true;
    }
    auto* component = entity + g_transmitComponentOffset;
    auto& owners = *reinterpret_cast<std::uint8_t*>(component + g_transmitOwnersOffset);
    if (owners == 0) {
        owners = 1;
    }
    constexpr auto modes = FL_EDICT_ALWAYS | FL_EDICT_DONTSEND | FL_EDICT_PVSCHECK;
    if ((g_setTransmitState(component, FL_EDICT_DONTSEND) & modes) == FL_EDICT_DONTSEND) {
        return true;
    }
    if (__s2sdk_PrintToServer) {
        s2sdk::PrintToServer(plg::string(std::format("[Imomoe NativeBase] SilhouetteGlow: could not disable transmit for handle={}", handle)));
    }
    return false;
}

} // namespace

bool ShutdownSilhouetteGlow() noexcept {
    try {
        g_glowSchema = {};
        if (!g_transmitListening && !g_deletedListening && !g_mapHookAttached) {
            const std::lock_guard lock(g_transmitMutex);
            g_table.ClearAll();
            return true;
        }
        if (g_finishSnapshots && g_network) {
            g_finishSnapshots(g_network);
        }
        bool disableClean = true;
        std::vector<std::int32_t> handles;
        {
            const std::lock_guard lock(g_transmitMutex);
            for (const auto& rule : g_table.Rules()) {
                handles.push_back(rule.entity);
            }
        }
        for (const auto handle : handles) {
            if (!DisableRetiringEntityTransmit(handle)) {
                disableClean = false;
            }
        }
        const bool transmitClean = DetachTransmitHook();
        if (g_deletedListening && __s2sdk_OnEntityDeleted_Unregister) {
            s2sdk::OnEntityDeleted_Unregister(EntityDeleted);
            g_deletedListening = false;
        }
        const bool mapClean = DetachMapHook();
        if (transmitClean && !g_deletedListening && mapClean) {
            const std::lock_guard lock(g_transmitMutex);
            g_table.ClearAll();
            g_network = nullptr;
            g_gameEntities = nullptr;
            g_finishSnapshots = nullptr;
            g_setTransmitState = nullptr;
        }
        return disableClean && transmitClean && !g_deletedListening && mapClean;
    } catch (...) {
        return false;
    }
}

} // namespace funrounds::native::detail

using namespace funrounds::native::detail;

extern "C" PLUGIN_API bool HasEntityGlowSupport() noexcept {
    try {
        return ResolveGlowSchema();
    } catch (...) {
        return false;
    }
}

extern "C" PLUGIN_API bool SetEntityGlow(std::int32_t entityHandle, bool enabled, std::uint32_t rgba,
                                         std::int32_t glowType, std::int32_t range,
                                         std::int32_t rangeMin, std::int32_t team) noexcept {
    try {
        const GlowConfig config{enabled, rgba, glowType, range, rangeMin, team};
        if (!ValidateGlowConfig(config) || entityHandle == -1 || !ResolveGlowSchema() || IsPlayerPawn(entityHandle)) {
            return false;
        }
        auto* entity = static_cast<std::byte*>(EntityFromHandle(entityHandle));
        if (!entity || HandleFromEntity(entity) != entityHandle) {
            return false;
        }
        bool isModelEntity = false;
        for (auto* cls = reinterpret_cast<CEntityInstance*>(entity)->Schema_DynamicBinding().Get();
             cls != nullptr; cls = cls->GetParent()) {
            if (cls->m_pszName && std::string_view(cls->m_pszName) == "CBaseModelEntity") {
                isModelEntity = true;
                break;
            }
        }
        if (!isModelEntity) {
            return false;
        }

        auto* glow = entity + g_glowSchema.mGlow.offset;
        const std::uint8_t r = static_cast<std::uint8_t>(rgba & 0xFFu);
        const std::uint8_t g = static_cast<std::uint8_t>((rgba >> 8) & 0xFFu);
        const std::uint8_t b = static_cast<std::uint8_t>((rgba >> 16) & 0xFFu);
        const std::uint8_t a = static_cast<std::uint8_t>((rgba >> 24) & 0xFFu);
        const std::uint8_t colorBytes[4]{
            enabled ? r : std::uint8_t{0},
            enabled ? g : std::uint8_t{0},
            enabled ? b : std::uint8_t{0},
            enabled ? a : std::uint8_t{0},
        };
        const float colorVec[3]{
            enabled ? static_cast<float>(r) : 0.0f,
            enabled ? static_cast<float>(g) : 0.0f,
            enabled ? static_cast<float>(b) : 0.0f,
        };

        WriteSchemaMember(glow, g_glowSchema.fGlowColor, colorVec);
        WriteSchemaMember(glow, g_glowSchema.glowColorOverride, colorBytes);
        WriteSchemaMember(glow, g_glowSchema.iGlowType, enabled ? glowType : std::int32_t{0});
        WriteSchemaMember(glow, g_glowSchema.iGlowTeam, enabled ? team : std::int32_t{-1});
        WriteSchemaMember(glow, g_glowSchema.nGlowRange, enabled ? range : std::int32_t{0});
        WriteSchemaMember(glow, g_glowSchema.nGlowRangeMin, enabled ? rangeMin : std::int32_t{0});
        WriteSchemaMember(glow, g_glowSchema.bFlashing, false);
        WriteSchemaMember(glow, g_glowSchema.bGlowing, enabled);

        s2sdk::ChangeEntityState2(entity, g_glowSchema.mGlow.offset, -1);
        return true;
    } catch (...) {
        return false;
    }
}

extern "C" PLUGIN_API bool HasEntityViewerTransmitSupport() noexcept {
    try {
        return TransmitPrerequisitesReady();
    } catch (...) {
        return false;
    }
}

extern "C" PLUGIN_API bool SetEntityViewerTransmitTable(const plg::vector<std::int32_t>& handles,
                                                       const plg::vector<std::uint64_t>& viewerMasks,
                                                       const plg::vector<std::uint64_t>& forcePvsMasks) noexcept {
    try {
        if (handles.size() != viewerMasks.size() || handles.size() != forcePvsMasks.size()) {
            return false;
        }
        if (!handles.empty()) {
            if (!EnsureTransmitHooks() || g_gameThread != std::this_thread::get_id()) {
                return false;
            }
        }
        const std::lock_guard lock(g_transmitMutex);
        return g_table.Replace(handles.data(), viewerMasks.data(), forcePvsMasks.data(), handles.size());
    } catch (...) {
        return false;
    }
}

extern "C" PLUGIN_API bool RetireEntityViewerTransmit(std::int32_t entityHandle) noexcept {
    try {
        if (entityHandle == -1) {
            return true;
        }
        if ((!g_transmitListening && !EnsureTransmitHooks()) || g_gameThread != std::this_thread::get_id()) {
            return false;
        }
        const std::lock_guard lock(g_transmitMutex);
        auto* entity = EntityFromHandle(entityHandle);
        if (!entity || HandleFromEntity(entity) != entityHandle) {
            (void)g_table.EraseDeleted(entityHandle);
            return true;
        }
        g_table.Retire(entityHandle);
        return true;
    } catch (...) {
        return false;
    }
}
