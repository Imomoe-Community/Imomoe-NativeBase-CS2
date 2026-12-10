// Copyright (C) 2026 Mai Ooizumi
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "touch.cpp"

#include <cstdlib>
#include <iostream>
#include <new>

namespace plg {
decltype(Log) Log = [](std::string_view, Severity, const source_location&) {};
decltype(BeginZone) BeginZone = [](std::string_view, const source_location&) -> zone { return 0; };
decltype(EndZone) EndZone = nullptr;
} // namespace plg

namespace {
using namespace funrounds::native::detail;
using Phase = polyhook::CallbackType;
using Result = polyhook::ResultType;

struct Implementation {
    bool hooked{};
    polyhook::CallbackHandler pre{};
    unsigned inFlight{};
} first, second;
void* firstTable[]{&first};
void* secondTable[]{&second};
struct Entity { void** table; } entities[]{{firstTable}, {secondTable}};
enum class Resubscribe { Never, OnUnwind, BeforeUpdate };
Resubscribe resubscribe{};
bool failNextAllocation{}, testAllocation{};
int calls{}, originalCalls{}, unhookFailuresLeft{}, warnings{};

void Check(bool value, const char* message) {
    if (!value) { std::cerr << message << '\n'; std::exit(1); }
}

Result Fire() {
    void* args[]{&entities[0], nullptr};
    ++first.inFlight;
    const auto result = first.pre ? first.pre(&first, args, 2, nullptr, Phase::Pre) : Result::Ignored;
    if (result == Result::Ignored) ++originalCalls;
    --first.inFlight;
    return result;
}

std::int32_t Other(std::int32_t, std::int32_t) { return 0; }
std::int32_t Self(std::int32_t, std::int32_t) {
    ++calls;
    Check(first.inFlight <= 2, "unsubscribed consumer received another Touch");
    if (first.inFlight == 1) {
        Check(Fire() == Result::Supercede, "nested callback lost its veto");
        if (resubscribe == Resubscribe::OnUnwind) Check(HookTouch(1, Other), "could not resubscribe on outer unwind");
        return 0; // PolyHook must still be able to call the original.
    }
    Check(UnhookTouch(Self), "self-unsubscribe failed");
    Check(first.pre && Fire() == Result::Ignored, "logical removal must be immediate");
    Check(HookTouch(2, Other), "could not add a different implementation during dispatch");
    return 1;
}
} // namespace

// Fail an allocation between successful detour creation and callback registration.
void* operator new(std::size_t size) {
    if (failNextAllocation) {
        failNextAllocation = false;
        throw std::bad_alloc();
    }
    if (void* memory = std::malloc(size ? size : 1)) return memory;
    throw std::bad_alloc();
}
void operator delete(void* memory) noexcept { std::free(memory); }
void operator delete(void* memory, std::size_t) noexcept { std::free(memory); }

namespace funrounds::native::detail {
bool EnsureEngine() { return true; }
int ProbeOffset(OffsetKey, std::source_location) noexcept { return 0; }
void* EntityFromHandle(std::int32_t handle) noexcept { return &entities[handle - 1]; }
std::int32_t HandleFromEntity(void* entity) noexcept { return entity == &entities[0] ? 1 : 2; }
} // namespace funrounds::native::detail

int main() {
    __polyhook_HookDetour = [](void* impl, polyhook::DataType, const plg::vector<polyhook::DataType>&,
                               int, const plg::string&) {
        static_cast<Implementation*>(impl)->hooked = true;
        failNextAllocation = testAllocation;
        return impl;
    };
    __polyhook_FindDetour = [](void* impl) { return static_cast<Implementation*>(impl)->hooked ? impl : nullptr; };
    __polyhook_AddCallback = [](void* impl, Phase, polyhook::CallbackHandler cb) {
        failNextAllocation = false;
        static_cast<Implementation*>(impl)->pre = cb;
        return true;
    };
    __polyhook_IsCallbackRegistered = [](void* impl, Phase, polyhook::CallbackHandler cb) {
        return static_cast<Implementation*>(impl)->pre == cb;
    };
    __polyhook_AreCallbacksRegistered = [](void* impl) { return static_cast<Implementation*>(impl)->pre != nullptr; };
    __polyhook_RemoveCallback = [](void* impl, Phase, polyhook::CallbackHandler) {
        auto& state = *static_cast<Implementation*>(impl);
        Check(!state.inFlight, "removed native callback inside its PolyHook dispatch");
        state.pre = nullptr;
        return true;
    };
    __polyhook_UnhookDetour = [](void* impl) {
        auto& state = *static_cast<Implementation*>(impl);
        Check(!state.inFlight, "destroyed an in-flight detour");
        if (impl == &first && unhookFailuresLeft > 0) {
            --unhookFailuresLeft;
            return false;
        }
        state.hooked = false;
        return true;
    };
    __polyhook_GetArgumentPointer = [](void* args, std::uint64_t index) { return static_cast<void**>(args)[index]; };

    for (const auto timing : {Resubscribe::Never, Resubscribe::OnUnwind, Resubscribe::BeforeUpdate}) {
        resubscribe = timing;
        calls = originalCalls = 0;
        testAllocation = true;
        Check(HookEntityTouchPre(1, Self), "recording the acquired detour required an allocation");
        testAllocation = false;
        Check(Fire() == Result::Ignored && calls == 2 && originalCalls == 2,
              "unsubscribing interrupted the nested or outer original Touch");
        Check(first.hooked, "removed implementation before returning to the engine");
        if (timing == Resubscribe::BeforeUpdate) Check(HookTouch(1, Other), "could not resubscribe before the update");
        // The next plugin update runs outside the engine's Touch dispatch.
        FlushDeferredTouchDetaches();
        Check(first.hooked == (timing != Resubscribe::Never) && second.hooked, "deferred cleanup ignored current subscriptions");
        Check(UnhookTouch(Other) && !first.hooked && !second.hooked, "final unsubscribe leaked a detour");
    }

    resubscribe = Resubscribe::Never;
    Check(HookTouch(1, Self) && Fire() == Result::Ignored, "could not queue the final detach");
    plg::Log = [](std::string_view, plg::Severity severity, const plg::source_location&) {
        if (severity == plg::Severity::Warning) ++warnings;
    };
    unhookFailuresLeft = 2;
    FlushDeferredTouchDetaches();
    Check(first.hooked && !first.pre, "failed deferred detach lost ownership or left a live callback");
    FlushDeferredTouchDetaches();
    Check(unhookFailuresLeft == 0, "did not retry on the next update");
    Check(warnings == 1, "repeated detach failure should warn once");
    FlushDeferredTouchDetaches();
    Check(!first.hooked, "next update did not finish the pending detach");
    Check(second.hooked, "retry detached an unrelated implementation");
    Check(UnhookTouch(Other) && !second.hooked, "final unsubscribe leaked the other detour");
}
