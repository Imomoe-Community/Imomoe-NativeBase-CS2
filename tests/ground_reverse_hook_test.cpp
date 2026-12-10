// Copyright (C) 2026 Mai Ooizumi
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "ground_reverse.cpp"

#include <cstdlib>
#include <iostream>

namespace plg {
decltype(Log) Log = [](std::string_view, Severity, const source_location&) {};
decltype(BeginZone) BeginZone = [](std::string_view, const source_location&) -> zone { return 0; };
decltype(EndZone) EndZone = nullptr;
} // namespace plg

namespace {
#if defined(_WIN32)
unsigned char callsite[]{0xF3, 0x0F, 0x11, 0x44, 0x24, 0x20};
#else
unsigned char callsite[]{0xE8, 0, 0, 0, 0, 0xE9};
#endif
void* liveHook{};
polyhook::CallbackHandler pre{};
int probes{}, installs{}, removals{};
bool engineReady{};

void Check(bool value, const char* message) {
    if (!value) { std::cerr << message << '\n'; std::exit(1); }
}
} // namespace

namespace funrounds::native::detail {
bool EnsureEngine() { return engineReady = true; }
void* ProbeSignature(SignatureKey, std::source_location) noexcept { ++probes; return callsite; }
int ProbeOffset(OffsetKey key, std::source_location) noexcept {
    return key.name().ends_with("::MatchWidth") ? static_cast<int>(sizeof(callsite)) : 0;
}
void InvalidGamedata(std::string_view, std::source_location) noexcept {}
bool ResolveSchemaField(const char*, const char*, std::size_t, SchemaField&, std::source_location) noexcept { return engineReady; }
bool ResolvePlayerPawnComponentChain(SchemaField&, std::source_location) noexcept { return true; }
void* EntityFromHandle(std::int32_t) noexcept { return nullptr; }
std::int32_t HandleFromEntity(void*) noexcept { return -1; }
bool IsPlayerPawn(std::int32_t) noexcept { return false; }
bool IsPlayerController(std::int32_t) noexcept { return false; }
} // namespace funrounds::native::detail

int main() {
    namespace native = funrounds::native::detail;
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
    __s2sdk_GetMaxClients = [] { return 0; };
    __s2sdk_IsClientInGame = __s2sdk_IsFakeClient = __s2sdk_IsEntityPlayerPawn = __s2sdk_IsEntityPlayerController =
        [](std::int32_t) { return false; };
    __s2sdk_PlayerSlotToEntHandle = [](std::int32_t) { return -1; };
    __s2sdk_GetClientPawn = [](std::int32_t) -> void* { return nullptr; };

    Check(native::SetGroundReverseActive(true, 5.5F), "fresh ground hook failed");
    const auto initialProbes = probes;
    Check(native::HasGroundReverseSupport(), "support rejected its own live detour");
    Check(native::SetGroundReverseActive(true, 9.0F), "acceleration update failed while active");
    Check(native::g_state.acceleration == 9.0F && pre && probes == initialProbes && installs == 1 && removals == 0,
          "acceleration update did not reuse the live hook");
    Check(native::ShutdownGroundReverse() && removals == 1 && !pre, "final disable did not release the hook");
    Check(!native::HasGroundReverseSupport(), "fresh support check accepted mismatching callsite bytes");
}
