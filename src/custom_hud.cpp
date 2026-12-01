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
#include <eiface.h>
#include <entityhandle.h>
#include <iserver.h>
#include <network_connection.pb.h>
#include <polyhook/polyhook.hpp>
#include <tier0/utlstring.h>
#include <tier0/utlsymbollarge.h>

#include <plugin_export.h>

#include "engine.hpp"
#include "hud_leases.hpp"

namespace funrounds::native::detail {
namespace {

using polyhook::CallbackType;
using polyhook::ResultType;
using Click = void (*)(std::uint64_t hud, std::int32_t slot, const plg::string& buttonId);
using Closed = void (*)(std::uint64_t hud, std::int32_t slot, std::int32_t reason);
using SetClass = void (*)(void*, CPlayerSlot, const CUtlString&, const CUtlString&, std::int32_t);
using SetText = void (*)(void*, CPlayerSlot, const CUtlString&, const CUtlString&, const CUtlString&);
using SetCapture = void (*)(void*, CPlayerSlot, bool);

struct Owner {
    Click click;
    Closed closed;
    bool closing{};
};

constexpr auto kLayoutClass = "CCSCustomHudLayout";
constexpr auto kLayoutField = "m_strLayout";
constexpr std::uint32_t kInvalidWire = 0x00ffffff;
constexpr std::array kEvents{"player_death", "player_team", "bot_takeover"};

HudLeases g_layouts;
std::map<HudOwnerId, Owner> g_owners;
std::map<int, std::uint64_t> g_sessions;
std::uint64_t g_generation{};
std::uint64_t g_map{1};
std::optional<int> g_closingSlot;
bool g_mapClosing{};
bool g_stopping{};
std::thread::id g_gameThread;

std::mutex g_transmitMutex;
std::map<std::int32_t, int> g_recipients; // -1 until published, and again until deletion.
void* g_network{};
void (*g_finishSnapshots)(void*){};
void* g_clients{};
int g_clientMessageSlot{-1};
polyhook::HookHandle g_clickHook{};
polyhook::HookHandle g_mapHook{};
bool g_ownsClickHook{};
bool g_listening{};
std::size_t g_eventCount{};

SetClass g_setClass{};
SetText g_setText{};
SetCapture g_setCapture{};
int g_layoutOffset{-1};

bool OnGameThread() {
    return g_gameThread == std::this_thread::get_id();
}

std::uint64_t NextGeneration() {
    const auto now = static_cast<std::uint64_t>(std::chrono::steady_clock::now().time_since_epoch().count());
    g_generation = std::max(g_generation + 1, now);
    return g_generation;
}

std::optional<HudConnection> Connection(int slot) {
    if (g_stopping || g_mapClosing || g_closingSlot == slot || slot < 0 || slot >= s2sdk::GetMaxClients() ||
        !s2sdk::IsClientInGame(slot)) return std::nullopt;
    const auto handle = s2sdk::PlayerSlotToEntHandle(slot);
    if (!EntityFromHandle(handle)) return std::nullopt;
    const auto [it, inserted] = g_sessions.try_emplace(slot, 0);
    if (inserted) it->second = NextGeneration();
    return HudConnection{slot, it->second, g_map, handle};
}

std::optional<HudCloseReason> Expired(const HudLayout& hud) {
    const int slot = hud.connection.slot;
    if (Connection(slot) != hud.connection) return HudCloseReason::Disconnect;
    if (static_cast<int>(s2sdk::GetClientTeam(slot)) != hud.team) return HudCloseReason::TeamChange;
    if (HandleFromEntity(s2sdk::GetClientPawn(slot)) != hud.pawn) return HudCloseReason::PawnChange;
    if (!EntityFromHandle(hud.entity)) return HudCloseReason::EntityRemoved;
    return std::nullopt;
}

void Publish(std::int32_t entity, int slot) {
    const std::lock_guard lock(g_transmitMutex);
    g_recipients.at(entity) = slot;
}

void FilterTransmit(const plg::vector<void*>& recipients) {
    const std::lock_guard lock(g_transmitMutex);
    for (auto* info : recipients) {
        if (!info) continue;
        const int slot = s2sdk::GetTransmitInfoPlayerSlot(info);
        for (const auto& [entity, recipient] : g_recipients) {
            if (recipient < 0 || recipient != slot) {
                s2sdk::ClearTransmitInfoEntity(info, entity);
                s2sdk::ClearTransmitInfoAlways(info, entity);
                s2sdk::ClearTransmitInfoOutOfPVS(info, entity);
                s2sdk::SetTransmitInfoNonPlayer(info, entity);
            }
        }
    }
}

void RetireEntity(const HudLayout& hud) {
    const auto slot = hud.connection.slot;
    auto* entity = EntityFromHandle(hud.entity);
    if (entity && hud.captured) g_setCapture(entity, CPlayerSlot(slot), false);
    Publish(hud.entity, -1);
    if (!entity) return;
    // Clear the resource before enqueuing deletion: manager reload can remove the
    // transmit filter while the engine still holds the retiring entity.
    auto* layout = reinterpret_cast<CUtlSymbolLarge*>(static_cast<std::byte*>(entity) + g_layoutOffset);
    *layout = CUtlSymbolLarge{};
    s2sdk::ChangeEntityState2(entity, g_layoutOffset, -1); // Entity field, not an embedded chainer.
    s2sdk::RemoveEntity(hud.entity);
}

void NotifyClosed(const HudLayout& hud, HudCloseReason reason) {
    const auto owner = g_owners.find(hud.owner);
    if (owner == g_owners.end() || !owner->second.closed) return;
    try {
        owner->second.closed(static_cast<std::uint64_t>(hud.id), hud.connection.slot, static_cast<int>(reason));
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
    const auto previous = g_closingSlot;
    g_closingSlot = slot;
    while (const auto id = g_layouts.First([slot](const auto& hud) { return hud.connection.slot == slot; })) {
        Close(*id, reason);
    }
    g_closingSlot = previous;
}

void CloseAll(HudCloseReason reason) {
    while (const auto id = g_layouts.First([](const auto&) { return true; })) Close(*id, reason);
}

void ClientDisconnected(int slot, s2sdk::NetworkDisconnectionReason) {
    g_sessions.erase(slot);
    CloseSlot(slot, g_mapClosing ? HudCloseReason::MapEnd : HudCloseReason::Disconnect);
}

void ClientSessionStarted(int slot) {
    CloseSlot(slot, HudCloseReason::Disconnect);
    g_sessions[slot] = NextGeneration();
}

void MapStarted() {
    ++g_map;
    g_mapClosing = false;
}

ResultType BeforeMapEnd(polyhook::HookHandle, polyhook::ParametersHandle params, int,
                        polyhook::ReturnHandle, CallbackType) {
    const auto reason = polyhook::GetArgument<std::int32_t>(params, 1);
    if (reason == NETWORK_DISCONNECT_LOOPDEACTIVATE || reason == NETWORK_DISCONNECT_EXITING) {
        g_mapClosing = true;
        CloseAll(HudCloseReason::MapEnd);
    }
    return ResultType::Ignored;
}

void EntityDeleted(std::int32_t entity) {
    {
        const std::lock_guard lock(g_transmitMutex);
        if (g_recipients.erase(entity) == 0) return;
    }
    if (const auto id = g_layouts.First([entity](const auto& hud) { return hud.entity == entity; })) {
        Close(*id, HudCloseReason::EntityRemoved);
    }
}

void ReapExpired(bool, bool, bool) {
    // Besides the game events, check the complete pawn handle for engine-side swaps.
    std::optional<HudCloseReason> reason;
    while (const auto id = g_layouts.First([&](const auto& hud) { return (reason = Expired(hud)).has_value(); })) {
        Close(*id, *reason);
    }
}

s2sdk::ResultType PlayerEvent(const plg::string& name, void* event, bool) {
    const auto reason = name == "player_death" ? HudCloseReason::Death :
                        name == "player_team" ? HudCloseReason::TeamChange : HudCloseReason::PawnChange;
    const int slot = s2sdk::GetEventPlayerSlot(event, "userid");
    if (slot >= 0) CloseSlot(slot, reason);
    return s2sdk::ResultType::Continue;
}

ResultType OnUserMessage(polyhook::HookHandle, polyhook::ParametersHandle params, int,
                         polyhook::ReturnHandle, CallbackType) {
    if (!OnGameThread() || g_stopping ||
        polyhook::GetArgument<std::int32_t>(params, 2) != CS_UM_CustomHudClicked) return ResultType::Ignored;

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
    const auto owner = g_owners.find(hud->owner);
    if (owner != g_owners.end() && owner->second.click) {
        try {
            const auto& buttonId = message.button_id();
            owner->second.click(static_cast<std::uint64_t>(*id), slot, plg::string(buttonId.data(), buttonId.size()));
        } catch (...) {
            plg::Log(std::format("HUD click callback threw for slot {}", slot),
                     plg::Severity::Warning, plg::source_location::current());
        }
    }
    return ResultType::Ignored;
}

bool DetachCallback(polyhook::HookHandle hook, CallbackType mode, polyhook::CallbackHandler callback) {
    if (!hook || !polyhook::IsCallbackRegistered(hook, mode, callback)) return true;
    (void)polyhook::RemoveCallback(hook, mode, callback);
    return !polyhook::IsCallbackRegistered(hook, mode, callback);
}

bool DetachHooks() {
    bool clickClean = DetachCallback(g_clickHook, CallbackType::Post, OnUserMessage);
    if (clickClean && g_ownsClickHook) {
        // Do not detach a target now shared by another observer.
        clickClean = polyhook::AreCallbacksRegistered(g_clickHook) ||
                     polyhook::UnhookVirtualTable(g_clients, g_clientMessageSlot) ||
                     !polyhook::FindVirtual(g_clients, g_clientMessageSlot);
    }
    if (clickClean) {
        g_clickHook = nullptr;
        g_ownsClickHook = false;
    }
    const bool mapClean = DetachCallback(g_mapHook, CallbackType::Pre, BeforeMapEnd);
    if (mapClean) g_mapHook = nullptr;
    return clickClean && mapClean;
}

bool BridgeUnavailable(const plg::string& reason) {
    s2sdk::PrintToServer(plg::string("[Imomoe NativeBase] Custom HUD unavailable: ") + reason);
    return false;
}

bool EnsureBridge() {
    if (g_listening) return true;
    if (!EnsureEngine() || !__s2sdk_QueryInterface || !__s2sdk_OnServerCheckTransmit_Register ||
        !__s2sdk_OnServerCheckTransmit_Unregister || !__polyhook_HookVirtualTable || !__polyhook_FindVirtual ||
        !__polyhook_FindVirtual2 || !__polyhook_UnhookVirtualTable) {
        return BridgeUnavailable("engine interfaces or PolyHook imports are not ready");
    }

    g_setClass = reinterpret_cast<SetClass>(ProbeSignature(SignatureKey{"CCSCustomHudLayout::SetHasClassForPlayer"}));
    g_setText = reinterpret_cast<SetText>(ProbeSignature(SignatureKey{"CCSCustomHudLayout::SetDialogVariableStringForPlayer"}));
    g_setCapture = reinterpret_cast<SetCapture>(ProbeSignature(SignatureKey{"CCSCustomHudLayout::SetInputCaptureEnabled"}));
    g_finishSnapshots = reinterpret_cast<decltype(g_finishSnapshots)>(
        ProbeSignature(SignatureKey{"CNetworkServerService::FinishSnapshotPreparation"}));
    g_layoutOffset = ProbeOffset(OffsetKey{"CCSCustomHudLayout::m_strLayout"});
    g_clientMessageSlot = ProbeOffset(OffsetKey{"IServerGameClients::ClientSvcUserMessage"});
    auto* messageEntry = ProbeSignature(SignatureKey{"IServerGameClients::ClientSvcUserMessage"});
    SchemaField field{};
    if (!g_setClass || !g_setText || !g_setCapture || !g_finishSnapshots || g_clientMessageSlot < 0 || !messageEntry ||
        !ResolveSchemaField(kLayoutClass, kLayoutField, sizeof(CUtlSymbolLarge), field) || field.offset != g_layoutOffset) {
        return BridgeUnavailable("native setters, receive slot or layout schema do not match gamedata");
    }

    g_clients = s2sdk::QueryInterface("server", INTERFACEVERSION_SERVERGAMECLIENTS);
    g_network = s2sdk::QueryInterface("engine2", NETWORKSERVERSERVICE_INTERFACE_VERSION);
    if (!g_clients || !g_network) return BridgeUnavailable("missing game-clients or network-server interface");
    if ((*static_cast<void***>(g_clients))[g_clientMessageSlot] != messageEntry) {
        return BridgeUnavailable("ClientSvcUserMessage slot does not match its signature");
    }
    auto mapEnd = &INetworkServerService::DisconnectGameNow;
    if (!DetachHooks()) return BridgeUnavailable("older hook registration has not detached");
    g_mapHook = polyhook::FindVirtual2(g_network, reinterpret_cast<void*&>(mapEnd));
    if (!g_mapHook || !polyhook::AddCallback(g_mapHook, CallbackType::Pre, BeforeMapEnd)) {
        return BridgeUnavailable("could not observe DisconnectGameNow before map teardown");
    }

    using enum polyhook::DataType;
    g_clickHook = polyhook::FindVirtual(g_clients, g_clientMessageSlot);
    if (!g_clickHook) {
        g_clickHook = polyhook::HookVirtualTable(g_clients, g_clientMessageSlot, Void,
            {Pointer, Int32, Int32, UInt32, Pointer}, -1, "IServerGameClients::ClientSvcUserMessage");
        g_ownsClickHook = g_clickHook != nullptr;
    }
    if (!g_clickHook || !polyhook::AddCallback(g_clickHook, CallbackType::Post, OnUserMessage)) {
        const auto error = polyhook::GetError();
        (void)DetachHooks();
        return BridgeUnavailable(plg::string("could not observe ClientSvcUserMessage: ") + error);
    }

    for (const auto* event : kEvents) {
        if (s2sdk::HookEvent(event, PlayerEvent, s2sdk::HookMode::Post) != s2sdk::EventHookError::Okay) {
            for (std::size_t i = 0; i < g_eventCount; ++i) {
                (void)s2sdk::UnhookEvent(kEvents[i], PlayerEvent, s2sdk::HookMode::Post);
            }
            g_eventCount = 0;
            (void)DetachHooks();
            return BridgeUnavailable(event);
        }
        ++g_eventCount;
    }
    s2sdk::OnServerCheckTransmit_Register(FilterTransmit);
    s2sdk::OnClientDisconnect_Register2(ClientDisconnected, 100);
    s2sdk::OnClientSessionStart_Register2(ClientSessionStarted, 100);
    s2sdk::OnMapStart_Register2(MapStarted, 100);
    s2sdk::OnEntityDeleted_Register(EntityDeleted);
    s2sdk::OnGameFrame_Register(ReapExpired);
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

} // namespace

void StartCustomHud() {
    g_gameThread = std::this_thread::get_id();
    // The loader can start a new plugin instance without unmapping this library.
    // Keep the ID sequence, but start with a fresh game lifecycle.
    g_stopping = false;
    g_mapClosing = false;
    ++g_map;
    g_sessions.clear();
}

bool ShutdownCustomHud() {
    g_stopping = true;
    CloseAll(HudCloseReason::ProviderUnload);
    g_owners.clear();
    if (g_listening) {
        // CheckTransmit may be on a snapshot worker. Join before removing the callback.
        g_finishSnapshots(g_network);
        s2sdk::OnServerCheckTransmit_Unregister(FilterTransmit);
        s2sdk::OnClientDisconnect_Unregister(ClientDisconnected);
        s2sdk::OnClientSessionStart_Unregister(ClientSessionStarted);
        s2sdk::OnMapStart_Unregister(MapStarted);
        s2sdk::OnEntityDeleted_Unregister(EntityDeleted);
        s2sdk::OnGameFrame_Unregister(ReapExpired);
        g_listening = false;
    }
    for (std::size_t i = 0; i < g_eventCount; ++i) {
        const auto result = s2sdk::UnhookEvent(kEvents[i], PlayerEvent, s2sdk::HookMode::Post);
        if (result != s2sdk::EventHookError::Okay && result != s2sdk::EventHookError::NotActive) return false;
    }
    g_eventCount = 0;
    if (!DetachHooks()) return false;
    const std::lock_guard lock(g_transmitMutex);
    g_recipients.clear();
    return true;
}

} // namespace funrounds::native::detail

using namespace funrounds::native::detail;

extern "C" PLUGIN_API std::uint64_t HudRegisterOwner(Click onClick, Closed onClosed) {
    if (!OnGameThread() || g_stopping || !EnsureBridge()) return 0;
    const auto owner = HudOwnerId{NextGeneration()};
    g_owners.emplace(owner, Owner{onClick, onClosed});
    return static_cast<std::uint64_t>(owner);
}

extern "C" PLUGIN_API void HudUnregisterOwner(std::uint64_t owner) {
    if (!OnGameThread()) return;
    const auto id = HudOwnerId{owner};
    const auto registered = g_owners.find(id);
    if (registered == g_owners.end()) return;
    registered->second.closing = true;
    while (const auto hud = g_layouts.First([id](const auto& item) { return item.owner == id; })) {
        Close(*hud, HudCloseReason::OwnerUnload);
    }
    g_owners.erase(id);
}

extern "C" PLUGIN_API std::uint64_t HudOpen(std::uint64_t owner, std::int32_t slot, const plg::string& resource) {
    if (!OnGameThread() || resource.empty() || !IsString(resource)) return 0;
    const auto ownerId = HudOwnerId{owner};
    const auto registered = g_owners.find(ownerId);
    if (registered == g_owners.end() || registered->second.closing) return 0;
    const auto connection = Connection(slot);
    if (!connection) return 0;

    const auto entity = s2sdk::CreateEntityByName("custom_hud_layout");
    if (!EntityFromHandle(entity)) return 0;
    const auto wire = static_cast<std::uint32_t>(CEntityHandle(entity).ToPackedInt());
    const auto id = HudId{NextGeneration()};
    if (wire >= kInvalidWire || !g_layouts.Add({id, ownerId, *connection, HandleFromEntity(s2sdk::GetClientPawn(slot)),
                    static_cast<int>(s2sdk::GetClientTeam(slot)), entity, wire})) {
        s2sdk::RemoveEntity(entity);
        return 0;
    }
    {
        const std::lock_guard lock(g_transmitMutex);
        g_recipients.emplace(entity, -1);
    }
    s2sdk::DispatchSpawn2(entity, {"layout", "observable"}, {resource, false});
    return g_layouts.Find(id) ? static_cast<std::uint64_t>(id) : 0;
}

extern "C" PLUGIN_API void HudClose(std::uint64_t hud) {
    if (OnGameThread()) Close(HudId{hud}, HudCloseReason::Explicit);
}

extern "C" PLUGIN_API bool HudSetClass(std::uint64_t id, const plg::string& panelId,
                                       const plg::string& className, bool enabled) {
    auto* hud = UsableHud(HudId{id});
    if (!hud || panelId.empty() || className.empty() || !IsString(panelId) || !IsString(className)) return false;
    g_setClass(EntityFromHandle(hud->entity), CPlayerSlot(hud->connection.slot),
               CUtlString(panelId.c_str()), CUtlString(className.c_str()), enabled ? 1 : 0);
    Publish(hud->entity, hud->connection.slot);
    return true;
}

extern "C" PLUGIN_API bool HudSetText(std::uint64_t id, const plg::string& panelId,
                                      const plg::string& variable, const plg::string& value) {
    auto* hud = UsableHud(HudId{id});
    if (!hud || panelId.empty() || variable.empty() || !IsString(panelId) || !IsString(variable) || !IsString(value)) {
        return false;
    }
    g_setText(EntityFromHandle(hud->entity), CPlayerSlot(hud->connection.slot),
              CUtlString(panelId.c_str()), CUtlString(variable.c_str()), CUtlString(value.c_str()));
    return true;
}

extern "C" PLUGIN_API bool HudSetCapture(std::uint64_t id, bool enabled) {
    auto* hud = UsableHud(HudId{id});
    if (!hud) return false;
    if (hud->captured == enabled) return true;
    std::optional<HudLayout> previous;
    if (enabled) {
        if (const auto captured = g_layouts.CaptureFor(hud->connection)) previous = Retire(*captured);
    }

    hud->captured = enabled;
    g_setCapture(EntityFromHandle(hud->entity), CPlayerSlot(hud->connection.slot), enabled);
    if (enabled) Publish(hud->entity, hud->connection.slot);
    if (previous) NotifyClosed(*previous, HudCloseReason::Replaced);
    return true;
}
