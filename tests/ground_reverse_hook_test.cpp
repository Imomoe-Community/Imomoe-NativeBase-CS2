// Copyright (C) 2026 Mai Ooizumi
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "ground_reverse.cpp"

#include <cstdlib>
#include <iostream>

IScriptVM* g_pScriptVM{};

namespace plg {
decltype(Log) Log = [](std::string_view, Severity, const source_location&) {};
decltype(BeginZone) BeginZone = [](std::string_view, const source_location&) -> zone { return 0; };
decltype(EndZone) EndZone = nullptr;
} // namespace plg

namespace {
namespace native = funrounds::native::detail;

#if defined(_WIN32)
unsigned char callsite[]{0xF3, 0x0F, 0x11, 0x44, 0x24, 0x20};
#else
unsigned char callsite[]{0xE8, 0, 0, 0, 0, 0xE9};
#endif
void* liveHook{};
polyhook::CallbackHandler pre{};
int probes{}, installs{}, removals{};
bool engineReady{};

struct Entity final : CEntityInstance {
    const CNetworkSerializerClassInfo* GetSerializerClassInfo() override { return nullptr; }
    SchemaMetaInfoHandle_t<CSchemaClassInfo> Schema_DynamicBinding() override { return {}; }
    std::uint32_t controllerBits{};
};

constexpr std::int32_t clientSlot = 1;
const CEntityHandle controllerRef{clientSlot + 1, 3};
const CEntityHandle recycledControllerRef{clientSlot + 1, 4};
const auto controllerHandle = funrounds::native::ToApiHandle(controllerRef.ToInt());
const auto pawnHandle = funrounds::native::ToApiHandle(CEntityHandle{40, 1}.ToInt());
CEntityIdentity controllerIdentity{};
Entity pawn{}, controller{};
void* resolvedPawn = &pawn;
void* slotPawn = &pawn;
std::int32_t slotControllerHandle = controllerHandle;
std::int32_t maxClients = 2;
bool clientInGame = true;
bool fakeClient = false;

void Check(bool value, const char* message) {
    if (!value) { std::cerr << message << '\n'; std::exit(1); }
}

void CheckGroundControl() {
    using enum native::GroundControlSource;

    controllerIdentity.m_EHandle = controllerRef;
    controller.m_pEntity = &controllerIdentity;
    pawn.controllerBits = controllerRef.ToInt();
    CNetworkVarChainer movement;
    movement.SetObject(&pawn);

    Check(native::ResolveCurrentControl(&movement) == Human, "current human was not resolved");
    fakeClient = true;
    Check(native::ResolveCurrentControl(&movement) == Bot, "IsFakeClient did not resolve the current BOT");

    slotControllerHandle = funrounds::native::ToApiHandle(recycledControllerRef.ToInt());
    Check(native::ResolveCurrentControl(&movement) == Unresolved, "stale takeover slot matched the controller index only");
    slotControllerHandle = controllerHandle;
    controllerIdentity.m_EHandle = recycledControllerRef;
    Check(native::ResolveCurrentControl(&movement) == Unresolved, "resolved controller had a different reference serial");
    controllerIdentity.m_EHandle = controllerRef;
    slotPawn = &controller;
    Check(native::ResolveCurrentControl(&movement) == Unresolved, "slot pointed to a different pawn");
    slotPawn = &pawn;
    resolvedPawn = &controller;
    Check(native::ResolveCurrentControl(&movement) == Unresolved, "pawn handle no longer resolved to the movement owner");
    resolvedPawn = &pawn;
    maxClients = clientSlot;
    Check(native::ResolveCurrentControl(&movement) == Unresolved, "controller index was outside the client range");
    maxClients = clientSlot + 1;
    clientInGame = false;
    Check(native::ResolveCurrentControl(&movement) == Unresolved, "disconnected client was accepted");
}
} // namespace

namespace funrounds::native::detail {
bool EnsureEngine() { return engineReady = true; }
void* ProbeSignature(SignatureKey, std::source_location) noexcept { ++probes; return callsite; }
int ProbeOffset(OffsetKey key, std::source_location) noexcept {
    return key.name().ends_with("::MatchWidth") ? static_cast<int>(sizeof(callsite)) : 0;
}
void InvalidGamedata(std::string_view, std::source_location) noexcept {}
bool ResolveSchemaField(const char*, const char*, std::size_t size, SchemaField& field, std::source_location) noexcept {
    const auto* object = reinterpret_cast<const std::byte*>(static_cast<CEntityInstance*>(&pawn));
    const auto* member = reinterpret_cast<const std::byte*>(&pawn.controllerBits);
    field = {static_cast<std::int32_t>(member - object), size};
    return engineReady;
}
bool ResolvePlayerPawnComponentChain(SchemaField& field, std::source_location) noexcept {
    field = {0, sizeof(CNetworkVarChainer)};
    return true;
}
void* EntityFromHandle(std::int32_t handle) noexcept {
    if (handle == pawnHandle) return resolvedPawn;
    return handle == controllerHandle ? &controller : nullptr;
}
std::int32_t HandleFromEntity(void* entity) noexcept {
    if (entity == &pawn) return pawnHandle;
    return entity == &controller ? controllerHandle : -1;
}
bool IsPlayerPawn(std::int32_t handle) noexcept { return handle == pawnHandle; }
bool IsPlayerController(std::int32_t handle) noexcept { return handle == controllerHandle; }
} // namespace funrounds::native::detail

int main() {
    __polyhook_HookDetour2 = [](void* address, const plg::string&) {
        ++installs;
        callsite[0] = 0; // The original instruction no longer matches while hooked.
        return liveHook = address;
    };
    __polyhook_FindDetour = [](void*) { return liveHook; };
    __polyhook_UnhookDetour = [](void*) { ++removals; liveHook = nullptr; return true; };
    __polyhook_AddCallback = [](void*, polyhook::CallbackType, polyhook::CallbackHandler cb) { pre = cb; return true; };
    __polyhook_IsCallbackRegistered = [](void*, polyhook::CallbackType, polyhook::CallbackHandler cb) { return pre == cb; };
    __polyhook_RemoveCallback = [](void*, polyhook::CallbackType, polyhook::CallbackHandler) { pre = nullptr; return true; };
    __polyhook_AreCallbacksRegistered = [](void*) { return pre != nullptr; };
    __polyhook_GetRegisterPointer = [](void*, polyhook::RegisterType) -> void* { return nullptr; };
    __polyhook_SetRegisterFloat = [](void*, polyhook::RegisterType, float) {};
    __s2sdk_GetGameConfigSignature = [](s2sdk::ConfigId, const plg::string&) -> void* { return callsite; };
    __s2sdk_GetMaxClients = [] { return maxClients; };
    __s2sdk_IsClientInGame = [](std::int32_t slot) { return slot == clientSlot && clientInGame; };
    __s2sdk_IsFakeClient = [](std::int32_t slot) { return slot == clientSlot && fakeClient; };
    __s2sdk_IsEntityPlayerPawn = native::IsPlayerPawn;
    __s2sdk_IsEntityPlayerController = native::IsPlayerController;
    __s2sdk_PlayerSlotToEntHandle = [](std::int32_t slot) { return slot == clientSlot ? slotControllerHandle : -1; };
    __s2sdk_GetClientPawn = [](std::int32_t slot) -> void* { return slot == clientSlot ? slotPawn : nullptr; };

    Check(native::SetGroundReverseActive(true, 5.5F), "fresh ground hook failed");
    const auto initialProbes = probes;
    Check(native::HasGroundReverseSupport(), "support rejected its own live detour");
    Check(native::SetGroundReverseActive(true, 9.0F), "acceleration update failed while active");
    Check(native::g_state.acceleration == 9.0F && pre && probes == initialProbes && installs == 1 && removals == 0,
          "acceleration update did not reuse the live hook");
    CheckGroundControl();
    Check(native::ShutdownGroundReverse() && removals == 1 && !pre, "final disable did not release the hook");
    Check(!native::HasGroundReverseSupport(), "fresh support check accepted mismatching callsite bytes");
}
