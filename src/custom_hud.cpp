// Copyright (C) 2026 Mai Ooizumi
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "custom_hud.hpp"

#include <array>
#include <chrono>
#include <format>
#include <map>
#include <mutex>
#include <thread>

#include <cstrike15_usermessages.pb.h>
#include <edict.h>
#include <eiface.h>
#include <entity2/entityclass.h>
#include <entity2/entityidentity.h>
#include <entity2/entityinstance.h>
#include <entityhandle.h>
#include <entitytypes.h>
#include <iserver.h>
#include <iservernetworkable.h>
#include <network_connection.pb.h>
#include <polyhook/polyhook.hpp>
#include <tier0/utlstring.h>
#include <tier0/utlsymbollarge.h>

#include <plugin_export.h>

#include "engine.hpp"
#include "hud_hooks.hpp"
#include "hud_leases.hpp"
#include "silhouette_glow_policy.hpp"

namespace funrounds::native::detail {
namespace {

using polyhook::CallbackType;
using polyhook::ResultType;
using Click = void (*)(std::uint64_t hud, std::int32_t slot, const plg::string& buttonId);
using Closed = void (*)(std::uint64_t hud, std::int32_t slot, std::int32_t reason);
using SetClass = void (*)(void*, CPlayerSlot, const CUtlString&, const CUtlString&, std::int32_t);
using SetText = void (*)(void*, CPlayerSlot, const CUtlString&, const CUtlString&, const CUtlString&);
using SetCapture = void (*)(void*, CPlayerSlot, bool);

constexpr auto kLayoutClass = "CCSCustomHudLayout";
constexpr auto kLayoutField = "m_strLayout";
constexpr std::uint32_t kInvalidWire = 0x00ffffff;
constexpr std::array kEvents{"player_death", "player_team", "bot_takeover"};

HudLeases g_layouts;
HudOwners<Click, Closed> g_owners;
std::map<int, std::uint64_t> g_sessions;
std::uint64_t g_generation{};
std::uint64_t g_map{1};
std::optional<int> g_closingSlot;
std::optional<int> g_closingLifeSlot;
bool g_mapClosing{};
bool g_stopping{};
std::thread::id g_gameThread;

std::mutex g_transmitMutex;
std::map<std::int32_t, int> g_recipients; // -1 until published, and again until deletion.
void* g_network{};
ISource2GameEntities* g_gameEntities{};
void (*g_finishSnapshots)(void*){};
void* g_clients{};
int g_clientMessageSlot{-1};
HudVirtualAttachment g_clickHook;
HudVirtualAttachment g_mapHook;
bool g_listening{};
bool g_transmitListening{};
std::array<bool, kEvents.size()> g_hookedEvents{};

SetClass g_setClass{};
SetText g_setText{};
SetCapture g_setCapture{};
int g_layoutOffset{-1};
int g_transmitComponentOffset{-1};
int g_transmitOwnersOffset{-1};
std::uint32_t (*g_setTransmitState)(void*, std::uint32_t){};

bool OnGameThread() {
    return g_gameThread == std::this_thread::get_id();
}

std::uint64_t NextGeneration() {
    const auto now = static_cast<std::uint64_t>(std::chrono::steady_clock::now().time_since_epoch().count());
    g_generation = std::max(g_generation + 1, now);
    return g_generation;
}

std::optional<HudConnection> Connection(int slot, HudLifetime lifetime = HudLifetime::Connection) {
    if (g_stopping || g_mapClosing || g_closingSlot == slot || slot < 0 || slot >= s2sdk::GetMaxClients() ||
        (lifetime == HudLifetime::Life && g_closingLifeSlot == slot) ||
        !s2sdk::IsClientInGame(slot)) return std::nullopt;
    const auto handle = s2sdk::PlayerSlotToEntHandle(slot);
    if (!EntityFromHandle(handle)) return std::nullopt;
    const auto [it, inserted] = g_sessions.try_emplace(slot, 0);
    if (inserted) it->second = NextGeneration();
    return HudConnection{slot, it->second, g_map, handle};
}

std::optional<HudCloseReason> Expired(const HudLayout& hud) {
    const int slot = hud.connection.slot;
    return hud.Expired(Connection(slot, hud.lifetime),
        [slot] { return static_cast<int>(s2sdk::GetClientTeam(slot)); },
        [slot] { return HandleFromEntity(s2sdk::GetClientPawn(slot)); },
        [&] { return EntityFromHandle(hud.entity) != nullptr; });
}

void Publish(std::int32_t entity, int slot) {
    const std::lock_guard lock(g_transmitMutex);
    if (const auto it = g_recipients.find(entity); it != g_recipients.end()) {
        it->second = slot;
    }
}

ResultType FilterTransmit(polyhook::HookHandle, polyhook::ParametersHandle params, int,
                          polyhook::ReturnHandle, CallbackType) noexcept {
    if (!params) return ResultType::Ignored;
    try {
        const std::lock_guard lock(g_transmitMutex);
        if (g_recipients.empty()) return ResultType::Ignored;
        auto** infoList = polyhook::GetArgument<CCheckTransmitInfo**>(params, 1);
        const auto infoCount = polyhook::GetArgument<std::int32_t>(params, 2);
        auto* unionTransmitEdicts = polyhook::GetArgument<CBitVec<MAX_EDICTS>*>(params, 3);
        const auto* entityIndices = polyhook::GetArgument<const std::uint16_t*>(params, 6);
        const auto entityIndexCount = polyhook::GetArgument<std::int32_t>(params, 7);
        if (!infoList || infoCount <= 0) return ResultType::Ignored;
        const auto indexCount = entityIndexCount > 0 ? static_cast<std::size_t>(entityIndexCount) : 0u;

        for (const auto& [handle, recipient] : g_recipients) {
            auto* entity = static_cast<CEntityInstance*>(EntityFromHandle(handle));
            if (!entity || HandleFromEntity(entity) != handle) continue;
            const int entIndex = entity->GetEntityIndex().Get();
            if (entIndex < 0 || entIndex >= MAX_EDICTS) continue;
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
                if (!info) continue;
                const int slot = info->m_nPlayerSlot.Get();
                if (deleting || recipient < 0 || recipient != slot) {
                    if (info->m_pTransmitEntity) info->m_pTransmitEntity->Clear(entIndex);
                    if (info->m_pTransmitAlways) info->m_pTransmitAlways->Clear(entIndex);
                    if (info->m_pTransmitOutOfPVS) info->m_pTransmitOutOfPVS->Clear(entIndex);
                    if (info->m_pNonTransmitEntity) info->m_pNonTransmitEntity->Set(entIndex);
                } else if (canForceCrossPvs) {
                    // An owned HUD is independent of its world position and PVS.
                    if (info->m_pTransmitEntity) info->m_pTransmitEntity->Set(entIndex);
                    if (info->m_pNonTransmitEntity) info->m_pNonTransmitEntity->Clear(entIndex);
                    unionTransmitEdicts->Set(entIndex);
                }
            }
        }
    } catch (...) {
        // CheckTransmit runs inside the engine snapshot loop; never unwind across it.
    }
    return ResultType::Ignored;
}

void RetireEntity(const HudLayout& hud) {
    const auto slot = hud.connection.slot;
    auto* entity = EntityFromHandle(hud.entity);
    if (entity && hud.captured) g_setCapture(entity, CPlayerSlot(slot), false);
    Publish(hud.entity, -1);
    if (!entity) return;
    // Reset the layout before enqueueing deletion; the recipient stays denied
    // until deletion or the engine-level transmit state takes over at unload.
    auto* layout = reinterpret_cast<CUtlSymbolLarge*>(static_cast<std::byte*>(entity) + g_layoutOffset);
    *layout = CUtlSymbolLarge{};
    s2sdk::ChangeEntityState2(entity, g_layoutOffset, -1); // Entity field, not an embedded chainer.
    s2sdk::RemoveEntity(hud.entity);
}

void NotifyClosed(const HudLayout& hud, HudCloseReason reason) {
    try {
        g_owners.NotifyClosed(hud.owner, [&](Closed closed) {
            closed(static_cast<std::uint64_t>(hud.id), hud.connection.slot, static_cast<int>(reason));
        });
    } catch (...) {
        plg::Log(std::format("HUD close callback threw for slot {}", hud.connection.slot),
                 plg::Severity::Warning, plg::source_location::current());
    }
}

std::optional<HudLayout> Retire(HudId id, bool remove = true) {
    auto hud = g_layouts.Take(id); // Invalidate click dispatch before changing engine state.
    if (hud && remove) RetireEntity(*hud);
    return hud;
}

void Close(HudId id, HudCloseReason reason) {
    if (const auto hud = Retire(id, reason != HudCloseReason::EntityRemoved)) NotifyClosed(*hud, reason);
}

void CloseSlot(int slot, HudCloseReason reason) {
    // A gameplay owner's close callback can still use a connection-scoped menu.
    auto& closingSlot = IsHudLifeEvent(reason) ? g_closingLifeSlot : g_closingSlot;
    const auto previous = closingSlot;
    closingSlot = slot;
    while (const auto id = g_layouts.First([=](const auto& hud) { return hud.ClosesOnSlotEvent(slot, reason); })) {
        Close(*id, reason);
    }
    closingSlot = previous;
}

void CloseAll(HudCloseReason reason) {
    while (const auto id = g_layouts.First([](const auto&) { return true; })) Close(*id, reason);
}

void ClientDisconnected(int slot, s2sdk::NetworkDisconnectionReason) noexcept {
    try {
        g_sessions.erase(slot);
        CloseSlot(slot, g_mapClosing ? HudCloseReason::MapEnd : HudCloseReason::Disconnect);
    } catch (...) {
    }
}

void ClientSessionStarted(int slot) noexcept {
    try {
        CloseSlot(slot, HudCloseReason::Disconnect);
        g_sessions[slot] = NextGeneration();
    } catch (...) {
    }
}

void MapStarted() noexcept {
    try {
        ++g_map;
        g_layouts.ClearIssuedWires();
        g_mapClosing = false;
    } catch (...) {
    }
}

ResultType BeforeMapEnd(polyhook::HookHandle, polyhook::ParametersHandle params, int,
                        polyhook::ReturnHandle, CallbackType) noexcept {
    if (!params) return ResultType::Ignored;
    try {
        const auto reason = polyhook::GetArgument<std::int32_t>(params, 1);
        if (reason == NETWORK_DISCONNECT_LOOPDEACTIVATE || reason == NETWORK_DISCONNECT_EXITING) {
            g_mapClosing = true;
            CloseAll(HudCloseReason::MapEnd);
            g_layouts.ClearIssuedWires();
        }
    } catch (...) {
    }
    return ResultType::Ignored;
}

void EntityDeleted(std::int32_t entity) noexcept {
    try {
        {
            const std::lock_guard lock(g_transmitMutex);
            if (g_recipients.erase(entity) == 0) return;
        }
        if (const auto id = g_layouts.First([entity](const auto& hud) { return hud.entity == entity; })) {
            Close(*id, HudCloseReason::EntityRemoved);
        }
    } catch (...) {
    }
}

void ReapExpired(bool, bool, bool) noexcept {
    try {
        ReapLostCustomHudMenus();
        // Besides the game events, check the complete pawn handle for engine-side swaps.
        std::optional<HudCloseReason> reason;
        while (const auto id = g_layouts.First([&](const auto& hud) { return (reason = Expired(hud)).has_value(); })) {
            Close(*id, *reason);
        }
    } catch (...) {
    }
}

s2sdk::ResultType PlayerEvent(const plg::string& name, void* event, bool) noexcept {
    try {
        const auto reason = name == "player_death" ? HudCloseReason::Death :
                            name == "player_team" ? HudCloseReason::TeamChange : HudCloseReason::PawnChange;
        const int slot = s2sdk::GetEventPlayerSlot(event, "userid");
        if (slot >= 0) CloseSlot(slot, reason);
    } catch (...) {
    }
    return s2sdk::ResultType::Continue;
}

ResultType OnUserMessage(polyhook::HookHandle, polyhook::ParametersHandle params, int,
                         polyhook::ReturnHandle, CallbackType) noexcept {
    if (!params || !OnGameThread() || g_stopping) return ResultType::Ignored;
    try {
        if (polyhook::GetArgument<std::int32_t>(params, 2) != CS_UM_CustomHudClicked) return ResultType::Ignored;

        const auto slot = polyhook::GetArgument<std::int32_t>(params, 1);
        const auto size = polyhook::GetArgument<std::uint32_t>(params, 3);
        auto* bytes = polyhook::GetArgument<const void*>(params, 4);
        if (!bytes || size == 0 || size > 4096) return ResultType::Ignored;

        CCSUsrMsg_CustomHudClicked message;
        if (!message.ParseFromArray(bytes, static_cast<int>(size)) || !message.has_custom_hud_layout() ||
            message.custom_hud_layout() >= kInvalidWire || message.button_id().empty() ||
            message.button_id().find('\0') != std::string::npos) return ResultType::Ignored;
        const auto connection = Connection(slot);
        if (!connection) return ResultType::Ignored;
        const auto id = g_layouts.ClickFor(*connection, message.custom_hud_layout());
        auto* hud = id ? g_layouts.Find(*id) : nullptr;
        if (!hud || Expired(*hud)) return ResultType::Ignored;
        if (const auto click = g_owners.ClickFor(hud->owner)) {
            try {
                const auto& buttonId = message.button_id();
                click(static_cast<std::uint64_t>(*id), slot, plg::string(buttonId.data(), buttonId.size()));
            } catch (...) {
                plg::Log(std::format("HUD click callback threw for slot {}", slot),
                         plg::Severity::Warning, plg::source_location::current());
            }
        }
    } catch (...) {
    }
    return ResultType::Ignored;
}

bool DetachCallback(polyhook::HookHandle hook, CallbackType mode, polyhook::CallbackHandler callback) {
    if (!hook || !polyhook::IsCallbackRegistered(hook, mode, callback)) return true;
    (void)polyhook::RemoveCallback(hook, mode, callback);
    return !polyhook::IsCallbackRegistered(hook, mode, callback);
}

bool BridgeUnavailable(const plg::string& reason) {
    s2sdk::PrintToServer(plg::string("[Imomoe NativeBase] Custom HUD unavailable: ") + reason);
    return false;
}

polyhook::HookHandle FindMapHook() {
    auto mapEnd = &INetworkServerService::DisconnectGameNow;
    return polyhook::FindVirtual2(g_network, reinterpret_cast<void*&>(mapEnd));
}

bool DetachHooks() {
    return DetachHudHooks(g_hookedEvents,
        [](std::size_t i) {
            const auto result = s2sdk::UnhookEvent(kEvents[i], PlayerEvent, s2sdk::HookMode::Post);
            return result == s2sdk::EventHookError::Okay || result == s2sdk::EventHookError::NotActive;
        },
        [] {
            return g_clickHook.Detach(
                [] { return polyhook::FindVirtual(g_clients, g_clientMessageSlot); },
                [](auto hook) { return DetachCallback(hook, CallbackType::Post, OnUserMessage); },
                [](auto hook) { return polyhook::AreCallbacksRegistered(hook); },
                [] {
                    if (polyhook::UnhookVirtualTable(g_clients, g_clientMessageSlot)) return true;
                    return BridgeUnavailable(plg::string("ClientSvcUserMessage detach failed: ") + polyhook::GetError());
                });
        },
        [] {
            return g_mapHook.Detach(FindMapHook,
                [](auto hook) { return DetachCallback(hook, CallbackType::Pre, BeforeMapEnd); },
                [](auto) { return false; }, [] { return false; });
        });
}

bool RollBackHooks(const plg::string& reason) {
    BridgeUnavailable(reason);
    if (!DetachHooks()) BridgeUnavailable("hook rollback could not be verified");
    return false;
}

bool DetachTransmit() {
    if (!g_transmitListening) return true;
    // Drain any snapshot before transferring the denial from our filter to the
    // engine's entity-indexed DONTSEND bit. A queued entity can outlive this DLL.
    g_finishSnapshots(g_network);
    bool callbackClean = true;
    const bool entitiesClean = DetachHudTransmit(g_transmitMutex, g_recipients,
        [](std::int32_t handle) {
            auto* entity = static_cast<std::byte*>(EntityFromHandle(handle));
            if (!entity) return true;
            auto* component = entity + g_transmitComponentOffset;
            auto& owners = *reinterpret_cast<std::uint8_t*>(component + g_transmitOwnersOffset);
            if (owners == 0) owners = 1; // Prevent UpdateTransmitState from restoring the stock HUD mode.
            constexpr auto modes = FL_EDICT_ALWAYS | FL_EDICT_DONTSEND | FL_EDICT_PVSCHECK;
            if ((g_setTransmitState(component, FL_EDICT_DONTSEND) & modes) == FL_EDICT_DONTSEND) return true;
            return BridgeUnavailable(plg::string(std::format("could not disable transmit for retiring HUD handle={}", handle)));
        },
        [&] {
            if (g_gameEntities && __polyhook_FindVirtual2 && __polyhook_IsCallbackRegistered && __polyhook_RemoveCallback) {
                auto checkTransmit = &ISource2GameEntities::CheckTransmit;
                const auto hook = polyhook::FindVirtual2(g_gameEntities, reinterpret_cast<void*&>(checkTransmit));
                callbackClean = DetachCallback(hook, CallbackType::Post, FilterTransmit);
            } else {
                callbackClean = false;
            }
            if (callbackClean) {
                g_transmitListening = false;
                g_gameEntities = nullptr;
                const std::lock_guard lock(g_transmitMutex);
                g_recipients.clear();
            }
        });
    return entitiesClean && callbackClean;
}

bool EnsureBridge() {
    if (g_listening) return true;
    if (!EnsureEngine() || !__s2sdk_QueryInterface ||
        !__polyhook_HookVirtualTable || !__polyhook_FindVirtual || !__polyhook_FindVirtual2 ||
        !__polyhook_UnhookVirtualTable || !__polyhook_GetOriginalAddr ||
        !__polyhook_AddCallback || !__polyhook_RemoveCallback || !__polyhook_IsCallbackRegistered ||
        !__polyhook_AreCallbacksRegistered || !__polyhook_GetError ||
        !__polyhook_GetArgumentInt32 || !__polyhook_GetArgumentUInt32 || !__polyhook_GetArgumentPointer) {
        return BridgeUnavailable("engine interfaces or PolyHook imports are not ready");
    }
    if (g_transmitListening || !DetachHooks()) return BridgeUnavailable("older hook registration has not detached");

    g_setClass = reinterpret_cast<SetClass>(ProbeSignature(SignatureKey{"CCSCustomHudLayout::SetHasClassForPlayer"}));
    g_setText = reinterpret_cast<SetText>(ProbeSignature(SignatureKey{"CCSCustomHudLayout::SetDialogVariableStringForPlayer"}));
    g_setCapture = reinterpret_cast<SetCapture>(ProbeSignature(SignatureKey{"CCSCustomHudLayout::SetInputCaptureEnabled"}));
    g_finishSnapshots = reinterpret_cast<decltype(g_finishSnapshots)>(
        ProbeSignature(SignatureKey{"CNetworkServerService::FinishSnapshotPreparation"}));
    g_setTransmitState = reinterpret_cast<decltype(g_setTransmitState)>(
        ProbeSignature(SignatureKey{"CNetworkTransmitComponent::SetTransmitState"}));
    g_layoutOffset = ProbeOffset(OffsetKey{"CCSCustomHudLayout::m_strLayout"});
    g_transmitComponentOffset = ProbeOffset(OffsetKey{"CBaseEntity::m_NetworkTransmitComponent"});
    g_transmitOwnersOffset = ProbeOffset(OffsetKey{"CNetworkTransmitComponent::m_nTransmitStateOwnedCounter"});
    g_clientMessageSlot = ProbeOffset(OffsetKey{"IServerGameClients::ClientSvcUserMessage"});
    auto* messageEntry = ProbeSignature(SignatureKey{"IServerGameClients::ClientSvcUserMessage"});
    SchemaField field{};
    if (!g_setClass || !g_setText || !g_setCapture || !g_finishSnapshots || !g_setTransmitState ||
        g_clientMessageSlot < 0 || !messageEntry ||
        !ResolveSchemaField(kLayoutClass, kLayoutField, sizeof(CUtlSymbolLarge), field) || field.offset != g_layoutOffset ||
        !ResolveSchemaField("CBaseEntity", "m_NetworkTransmitComponent", 0, field) ||
        field.offset != g_transmitComponentOffset ||
        !ResolveSchemaField("CNetworkTransmitComponent", "m_nTransmitStateOwnedCounter", sizeof(std::uint8_t), field) ||
        field.offset != g_transmitOwnersOffset) {
        return BridgeUnavailable("native setters, receive slot or layout schema do not match gamedata");
    }

    g_clients = s2sdk::QueryInterface("server", INTERFACEVERSION_SERVERGAMECLIENTS);
    g_network = s2sdk::QueryInterface("engine2", NETWORKSERVERSERVICE_INTERFACE_VERSION);
    g_gameEntities = static_cast<ISource2GameEntities*>(
        s2sdk::QueryInterface("server", INTERFACEVERSION_SERVERGAMEENTS));
    if (!g_clients || !g_network || !g_gameEntities) {
        return BridgeUnavailable("missing game-clients, game-entities or network-server interface");
    }
    auto clickHook = polyhook::FindVirtual(g_clients, g_clientMessageSlot);
    const auto original = clickHook ? polyhook::GetOriginalAddr(clickHook)
                                    : (*static_cast<void***>(g_clients))[g_clientMessageSlot];
    if (original != messageEntry) {
        return BridgeUnavailable("ClientSvcUserMessage slot does not match its signature");
    }
    const auto mapHook = FindMapHook();
    if (mapHook) g_mapHook.Track();
    if (!mapHook || !polyhook::AddCallback(mapHook, CallbackType::Pre, BeforeMapEnd)) {
        return RollBackHooks("could not observe DisconnectGameNow before map teardown");
    }

    using enum polyhook::DataType;
    const bool ownClickHook = !clickHook;
    if (ownClickHook) {
        clickHook = polyhook::HookVirtualTable(g_clients, g_clientMessageSlot, Void,
            {Pointer, Int32, Int32, UInt32, Pointer}, -1, "IServerGameClients::ClientSvcUserMessage");
    }
    if (clickHook) g_clickHook.Track(ownClickHook);
    if (!clickHook || !polyhook::AddCallback(clickHook, CallbackType::Post, OnUserMessage)) {
        return RollBackHooks(plg::string("could not observe ClientSvcUserMessage: ") + polyhook::GetError());
    }

    for (std::size_t i = 0; i < kEvents.size(); ++i) {
        if (s2sdk::HookEvent(kEvents[i], PlayerEvent, s2sdk::HookMode::Post) != s2sdk::EventHookError::Okay) {
            return RollBackHooks(kEvents[i]);
        }
        g_hookedEvents[i] = true;
    }
    auto checkTransmit = &ISource2GameEntities::CheckTransmit;
    const auto transmitHook = polyhook::FindVirtual2(g_gameEntities, reinterpret_cast<void*&>(checkTransmit));
    if (!transmitHook || !polyhook::AddCallback(transmitHook, CallbackType::Post, FilterTransmit)) {
        return RollBackHooks("could not observe CheckTransmit for custom HUD filtering");
    }
    g_transmitListening = true;
    s2sdk::OnClientDisconnect_Register2(ClientDisconnected, 100);
    s2sdk::OnClientSessionStart_Register2(ClientSessionStarted, 100);
    s2sdk::OnMapStart_Register2(MapStarted, 100);
    s2sdk::OnEntityDeleted_Register(EntityDeleted);
    g_listening = true;
    return true;
}

bool IsString(const plg::string& text) {
    return text.find('\0') == plg::string::npos;
}

HudLayout* UsableHud(HudId id) {
    if (!OnGameThread() || g_stopping || g_mapClosing) return nullptr;
    auto* hud = g_layouts.Find(id);
    return hud && !Expired(*hud) ? hud : nullptr;
}

std::uint64_t OpenHud(std::uint64_t owner, int slot, const plg::string& resource, HudLifetime lifetime) {
    if (!OnGameThread() || !resource.ends_with(".vxml_c") || !IsString(resource)) return 0;
    const auto ownerId = HudOwnerId{owner};
    const auto connection = Connection(slot, lifetime);
    if (!connection) return 0;

    const auto prepared = g_owners.CreateBoundEntity(ownerId, *connection, []() -> std::optional<std::int32_t> {
        const auto entity = s2sdk::CreateEntityByName("custom_hud_layout");
        return EntityFromHandle(entity) ? std::optional{entity} : std::nullopt;
    }, [slot, lifetime] { return Connection(slot, lifetime); }, [](auto entity) { s2sdk::RemoveEntity(entity); });
    if (!prepared) return 0;
    const auto entity = *prepared;
    const auto wire = static_cast<std::uint32_t>(CEntityHandle(entity).ToPackedInt());
    const auto id = HudId{NextGeneration()};
    HudLayout layout{id, ownerId, *connection, 0, 0, entity, wire, false, lifetime};
    if (lifetime == HudLifetime::Life) {
        layout.pawn = HandleFromEntity(s2sdk::GetClientPawn(slot));
        layout.team = static_cast<int>(s2sdk::GetClientTeam(slot));
    }
    if (wire >= kInvalidWire || !g_layouts.Add(layout)) {
        s2sdk::RemoveEntity(entity);
        return 0;
    }
    {
        const std::lock_guard lock(g_transmitMutex);
        g_recipients.emplace(entity, -1);
    }
    s2sdk::DispatchSpawn2(entity, {"layout"}, {resource});
    return g_layouts.Find(id) ? static_cast<std::uint64_t>(id) : 0;
}

} // namespace

std::uint64_t OpenMenuHud(std::uint64_t owner, int slot, const plg::string& resource) {
    return OpenHud(owner, slot, resource, HudLifetime::Connection);
}

void StartCustomHud() {
    try {
        g_gameThread = std::this_thread::get_id();
        // The loader can start a new plugin instance without unmapping this library.
        // Keep the ID sequence, but start with a fresh game lifecycle.
        g_stopping = false;
        g_mapClosing = false;
        ++g_map;
        g_sessions.clear();
        g_layouts.ClearIssuedWires();
        StartCustomHudMenu();
        s2sdk::OnGameFrame_Register(ReapExpired);
    } catch (...) {
    }
}

bool ShutdownCustomHud() {
    try {
        g_stopping = true;
        s2sdk::OnGameFrame_Unregister(ReapExpired);
        ShutdownCustomHudMenu();
        CloseAll(HudCloseReason::ProviderUnload);
        g_layouts.ClearIssuedWires();
        g_owners.Clear();
        const bool transmitClean = DetachTransmit();
        if (g_listening) {
            s2sdk::OnClientDisconnect_Unregister(ClientDisconnected);
            s2sdk::OnClientSessionStart_Unregister(ClientSessionStarted);
            s2sdk::OnMapStart_Unregister(MapStarted);
            s2sdk::OnEntityDeleted_Unregister(EntityDeleted);
            g_listening = false;
        }
        const bool hooksClean = DetachHooks();
        return transmitClean && hooksClean;
    } catch (...) {
        return false;
    }
}

} // namespace funrounds::native::detail

using namespace funrounds::native::detail;

extern "C" PLUGIN_API std::uint64_t HudRegisterOwner(Click onClick, Closed onClosed) {
    try {
        if (!OnGameThread() || g_stopping || !EnsureBridge()) return 0;
        const auto owner = HudOwnerId{NextGeneration()};
        g_owners.Register(owner, onClick, onClosed);
        return static_cast<std::uint64_t>(owner);
    } catch (...) {
        return 0;
    }
}

extern "C" PLUGIN_API void HudUnregisterOwner(std::uint64_t owner) {
    try {
        if (!OnGameThread()) return;
        g_owners.Unregister(HudOwnerId{owner}, g_layouts, [](HudId hud) { Close(hud, HudCloseReason::OwnerUnload); });
    } catch (...) {
    }
}

extern "C" PLUGIN_API std::uint64_t HudOpen(std::uint64_t owner, std::int32_t slot, const plg::string& resource) {
    try {
        return OpenHud(owner, slot, resource, HudLifetime::Life);
    } catch (...) {
        return 0;
    }
}

extern "C" PLUGIN_API std::uint64_t HudOpenConnection(std::uint64_t owner, std::int32_t slot,
                                                      const plg::string& resource) {
    try {
        return OpenHud(owner, slot, resource, HudLifetime::Connection);
    } catch (...) {
        return 0;
    }
}

extern "C" PLUGIN_API bool HasHudCapture(std::int32_t slot) {
    try {
        if (!OnGameThread() || g_stopping || g_mapClosing) return false;
        const auto connection = Connection(slot);
        return connection && g_layouts.CaptureFor(*connection).has_value();
    } catch (...) {
        return false;
    }
}

extern "C" PLUGIN_API void HudClose(std::uint64_t hud) {
    try {
        if (OnGameThread()) Close(HudId{hud}, HudCloseReason::Explicit);
    } catch (...) {
    }
}

extern "C" PLUGIN_API bool HudSetClass(std::uint64_t id, const plg::string& panelId,
                                       const plg::string& className, bool enabled) {
    try {
        auto* hud = UsableHud(HudId{id});
        if (!hud || panelId.empty() || className.empty() || !IsString(panelId) || !IsString(className)) return false;
        g_setClass(EntityFromHandle(hud->entity), CPlayerSlot(hud->connection.slot),
                   CUtlString(panelId.c_str()), CUtlString(className.c_str()), enabled ? 1 : 0);
        Publish(hud->entity, hud->connection.slot);
        return true;
    } catch (...) {
        return false;
    }
}

extern "C" PLUGIN_API bool HudSetText(std::uint64_t id, const plg::string& panelId,
                                      const plg::string& variable, const plg::string& value) {
    try {
        auto* hud = UsableHud(HudId{id});
        if (!hud || panelId.empty() || variable.empty() || !IsString(panelId) || !IsString(variable) || !IsString(value)) {
            return false;
        }
        g_setText(EntityFromHandle(hud->entity), CPlayerSlot(hud->connection.slot),
                  CUtlString(panelId.c_str()), CUtlString(variable.c_str()), CUtlString(value.c_str()));
        return true;
    } catch (...) {
        return false;
    }
}

bool funrounds::native::detail::SetCaptureForHud(std::uint64_t id, bool enabled, bool replace) {
    auto* hud = UsableHud(HudId{id});
    if (!hud) return false;
    if (hud->captured == enabled) return true;
    std::optional<HudLayout> previous;
    if (enabled) {
        if (const auto captured = g_layouts.CaptureFor(hud->connection)) {
            if (!replace) return false;
            previous = Retire(*captured);
        }
    }

    hud->captured = enabled;
    g_setCapture(EntityFromHandle(hud->entity), CPlayerSlot(hud->connection.slot), enabled);
    if (enabled) Publish(hud->entity, hud->connection.slot);
    if (previous) NotifyClosed(*previous, HudCloseReason::Replaced);
    return true;
}

extern "C" PLUGIN_API bool HudSetCapture(std::uint64_t id, bool enabled) {
    try {
        return SetCaptureForHud(id, enabled, true);
    } catch (...) {
        return false;
    }
}

extern "C" PLUGIN_API bool RefreshCustomHudMenu(std::int32_t slot, std::uint32_t menuId) {
    try {
        return OnGameThread() && RefreshMenuHud(slot, menuId);
    } catch (...) {
        return false;
    }
}

extern "C" PLUGIN_API bool SetCustomHudMenuCapture(std::int32_t slot, std::uint32_t menuId, bool captured) {
    try {
        return OnGameThread() && SetMenuHudCapture(slot, menuId, captured);
    } catch (...) {
        return false;
    }
}

extern "C" PLUGIN_API bool SetCustomHudMenuToggle(std::uint32_t menuId, const plg::string& label, bool checked,
                                                 CustomHudMenuToggleCallback onToggle) {
    try {
        return OnGameThread() && SetMenuHudToggle(menuId, label, checked, onToggle);
    } catch (...) {
        return false;
    }
}

extern "C" PLUGIN_API bool SetCustomHudMenuSubtitle(std::uint32_t menuId, const plg::string& subtitle) {
    try {
        return OnGameThread() && SetMenuHudSubtitle(menuId, subtitle);
    } catch (...) {
        return false;
    }
}

extern "C" PLUGIN_API bool SetCustomHudMenuTimeout(std::uint32_t menuId, std::int32_t timeoutSeconds) {
    try {
        return OnGameThread() && SetMenuHudTimeout(menuId, timeoutSeconds);
    } catch (...) {
        return false;
    }
}

extern "C" PLUGIN_API bool SetCustomHudMenuPassiveHint(std::uint32_t menuId, const plg::string& hint) {
    try {
        return OnGameThread() && SetMenuHudPassiveHint(menuId, hint);
    } catch (...) {
        return false;
    }
}

extern "C" PLUGIN_API bool SetCustomHudMenuRootClass(std::uint32_t menuId, const plg::string& className, bool enabled) {
    try {
        return OnGameThread() && SetMenuHudRootClass(menuId, className, enabled);
    } catch (...) {
        return false;
    }
}
