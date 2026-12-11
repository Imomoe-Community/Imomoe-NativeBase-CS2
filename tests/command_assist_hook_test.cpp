// Copyright (C) 2026 Mai Ooizumi
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "target_attack.cpp"

#include <cstdlib>
#include <iostream>
#include <map>
#include <set>

namespace plg {
decltype(Log) Log = [](std::string_view, Severity, const source_location&) {};
decltype(BeginZone) BeginZone = [](std::string_view, const source_location&) -> zone { return 0; };
decltype(EndZone) EndZone = nullptr;
} // namespace plg

namespace {
namespace native = funrounds::native::detail;
using Phase = polyhook::CallbackType;
using Callback = polyhook::CallbackHandler;

struct Hook {
    std::map<Phase, std::set<Callback>> callbacks;
} runCommand, postEvent;
bool commandDetoured{};
int eventLookups{};
Callback rejectAdd{};

void Check(bool value, const char* message) {
    if (!value) { std::cerr << message << '\n'; std::exit(1); }
}

std::uint32_t First(std::int32_t, std::uint64_t, std::uint64_t, float&, float&,
                    std::uint64_t&, std::uint64_t&) { return 0; }
std::uint32_t Second(std::int32_t, std::uint64_t, std::uint64_t, float&, float&,
                     std::uint64_t&, std::uint64_t&) { return 1; }
void Weapon(std::int32_t, std::int32_t) {}
} // namespace

namespace funrounds::native::detail {
bool EnsureEngine() { return true; }
void* ProbeSignature(SignatureKey, std::source_location) noexcept { return &runCommand; }
int ProbeOffset(OffsetKey, std::source_location) noexcept { return 1; }
bool ResolveSchemaField(const char*, const char*, std::size_t size, SchemaField& field, std::source_location) noexcept {
    field = {0, size};
    return true;
}
bool ResolvePlayerPawnComponentChain(SchemaField&, std::source_location) noexcept { return true; }
void* EntityFromHandle(std::int32_t) noexcept { return nullptr; }
std::int32_t HandleFromEntity(void*) noexcept { return -1; }
bool IsPlayerController(std::int32_t) noexcept { return false; }
} // namespace funrounds::native::detail

int main() {
    __polyhook_HookDetour = [](void* address, polyhook::DataType, const plg::vector<polyhook::DataType>&,
                              int, const plg::string&) {
        commandDetoured = true;
        return address;
    };
    __polyhook_FindDetour = [](void* address) { return commandDetoured ? address : nullptr; };
    __polyhook_UnhookDetour = [](void*) { commandDetoured = false; return true; };
    __polyhook_FindVirtual2 = [](void*, void*) -> void* { ++eventLookups; return &postEvent; };
    __polyhook_AddCallback = [](void* handle, Phase phase, Callback callback) {
        if (callback == rejectAdd) return false;
        return static_cast<Hook*>(handle)->callbacks[phase].insert(callback).second;
    };
    __polyhook_IsCallbackRegistered = [](void* handle, Phase phase, Callback callback) {
        const auto& callbacks = static_cast<Hook*>(handle)->callbacks;
        const auto found = callbacks.find(phase);
        return found != callbacks.end() && found->second.contains(callback);
    };
    __polyhook_RemoveCallback = [](void* handle, Phase phase, Callback callback) {
        auto& callbacks = static_cast<Hook*>(handle)->callbacks;
        const auto found = callbacks.find(phase);
        if (found == callbacks.end() || !found->second.erase(callback)) return false;
        if (found->second.empty()) callbacks.erase(found);
        return true;
    };
    __polyhook_AreCallbacksRegistered = [](void* handle) { return !static_cast<Hook*>(handle)->callbacks.empty(); };
    __polyhook_GetArgumentPointer = [](void*, std::uint64_t) -> void* { return nullptr; };
    __polyhook_GetArgumentInt32 = [](void*, std::uint64_t) { return 0; };
    __polyhook_SetArgumentInt32 = [](void*, std::uint64_t, std::int32_t) {};
    __s2sdk_QueryInterface = [](const plg::string&, const plg::string&) -> void* { return &postEvent; };

    Check(SetCommandAssistCallback(true, First), "initial command assist registration failed");
    const int incumbentEventLookups = eventLookups;
    Check(!SetCommandAssistCallback(true, Second), "competing assist callback was accepted");
    Check(SetCommandAssistCallback(false, Second), "rejected assist owner could not finish cleanup");
    Check(native::attackPolicies.Assist() == First, "non-owner cleanup removed the incumbent assist callback");
    Check(__polyhook_IsCallbackRegistered(&runCommand, Phase::Post, native::FinishAssistCommandScope) &&
          __polyhook_IsCallbackRegistered(&postEvent, Phase::Pre, native::RestoreSynthesizedFireBullets),
          "competing assist registration or cleanup detached the incumbent's audio hooks");
    Check(SetCommandAssistCallback(true, First) && eventLookups == incumbentEventLookups,
          "existing assist ownership did not short-circuit before hook lookup");
    Check(SetCommandAssistCallback(false, First) && !commandDetoured && postEvent.callbacks.empty(),
          "owner disable did not release its hooks");
    Check(SetCommandAssistCallback(true, First), "assist registration after owner disable failed");
    Check(SetCommandAssistCallback(false, nullptr) && !commandDetoured && postEvent.callbacks.empty(),
          "unconditional disable did not release the assist hooks");

    rejectAdd = native::FinishAssistCommandScope;
    Check(!SetCommandAssistCallback(true, First) && !commandDetoured,
          "failed RunCommand Post registration leaked its new detour");

    Check(SetNativeWeaponCommandCallback(true, Weapon), "weapon command registration failed");
    rejectAdd = native::RestoreSynthesizedFireBullets;
    Check(!SetCommandAssistCallback(true, First) &&
          !__polyhook_IsCallbackRegistered(&runCommand, Phase::Post, native::FinishAssistCommandScope) &&
          __polyhook_IsCallbackRegistered(&runCommand, Phase::Post, native::DispatchWeaponCommand) &&
          commandDetoured, "failed FireBullets registration disturbed the shared detour");

    rejectAdd = native::FilterAttack;
    Check(!SetCommandAssistCallback(true, First) &&
          !__polyhook_IsCallbackRegistered(&runCommand, Phase::Post, native::FinishAssistCommandScope) &&
          __polyhook_IsCallbackRegistered(&runCommand, Phase::Post, native::DispatchWeaponCommand) &&
          postEvent.callbacks.empty(), "failed RunCommand Pre registration did not roll back both new audio hooks");
    Check(SetNativeWeaponCommandCallback(false, nullptr) && !commandDetoured, "shared detour did not release");
}
