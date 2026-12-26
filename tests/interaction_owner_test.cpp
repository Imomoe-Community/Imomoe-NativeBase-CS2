// Copyright (C) 2026 Mai Ooizumi
// SPDX-License-Identifier: AGPL-3.0-or-later

#include <cstdlib>
#include <iostream>
#include <map>
#include <set>
#include <source_location>

// Exercise the production resolvers without adding test exports to the plugin ABI.
#include "interactions.cpp"

namespace plg {
decltype(Log) Log = [](std::string_view, Severity, const source_location&) {};
decltype(BeginZone) BeginZone = [](std::string_view, const source_location&) -> zone { return 0; };
decltype(EndZone) EndZone = nullptr;
} // namespace plg

namespace {

int g_services{};
struct PawnFixture { std::int32_t controller{}; void* services{}; };
PawnFixture g_pawn{0, &g_services};
int g_weapon{};
constexpr std::int32_t kPawnHandle = 200;
constexpr std::int32_t kWeaponHandle = 300;
std::int32_t g_controller = 102;
bool g_controllerValid = true;
bool g_schemaAvailable = true;
bool g_pawnValid = true;
bool g_serviceMatches = true;
bool g_weaponOwned = true;
std::uint32_t g_inventorySlots{};

void Require(bool condition, const std::source_location& location = std::source_location::current()) {
    if (!condition) {
        std::cerr << "interaction owner check failed at " << location.line() << '\n';
        std::exit(1);
    }
}

std::int32_t MaxClients() { return 8; }
bool InGame(std::int32_t slot) { return slot == 2 || slot == 5; }
void* Pawn(std::int32_t slot) {
    if (!InGame(slot)) return nullptr;
    // Model the cached raw m_hController field read used by production.
    g_pawn.controller = g_controller;
    g_pawn.services = g_serviceMatches ? &g_services : nullptr;
    return &g_pawn;
}
std::int32_t SlotController(std::int32_t slot) { return 100 + slot; }
bool ValidHandle(std::int32_t handle) {
    return (g_pawnValid && handle == kPawnHandle) || handle == kWeaponHandle ||
           (g_controllerValid && (handle == 102 || handle == 105));
}
std::int32_t SchemaOffset(const plg::string&, const plg::string& field) {
    if (!g_schemaAvailable) return -1;
    if (field == "m_hController") return offsetof(PawnFixture, controller);
    if (field == "m_pUseServices") return offsetof(PawnFixture, services);
    return -1;
}
std::int32_t ConfigOffset(s2sdk::ConfigId, const plg::string&) { return 0; }
std::int64_t Schema(void* pawn, const plg::string&, const plg::string& field, std::int32_t) {
    return pawn == &g_pawn && field == "m_pUseServices" && g_serviceMatches
        ? static_cast<std::int64_t>(reinterpret_cast<std::uintptr_t>(&g_services)) : 0;
}
std::int32_t SchemaHandle(void* pawn, const plg::string& type, const plg::string& field, std::int32_t) {
    return pawn == &g_pawn && type == "CBasePlayerPawn" && field == "m_hController" ? g_controller : -1;
}
plg::string Classname(std::int32_t handle) { return handle == kWeaponHandle ? "weapon_healthshot" : "player"; }
plg::vector<std::int32_t> Weapons(std::int32_t slot) {
    g_inventorySlots |= std::uint32_t{1} << slot;
    return g_weaponOwned ? plg::vector<std::int32_t>{kWeaponHandle} : plg::vector<std::int32_t>{};
}

void CheckRejected() {
    using namespace funrounds::native::detail;
    std::int32_t pawn = -1;
    std::int32_t slot = -1;
    std::int32_t weapon = -1;
    Require(!ResolveUseServiceOwner(&g_services, pawn, slot));
    Require(!ResolveHealthshotOwner(&g_weapon, &g_pawn, pawn, weapon));
}

} // namespace

namespace funrounds::native::detail {

bool EnsureEngine() { return true; }
void* ProbeSignature(SignatureKey key, std::source_location) noexcept {
    return __s2sdk_GetGameConfigSignature ? s2sdk::GetGameConfigSignature(1, plg::string(key.name().data(), key.name().size())) : nullptr;
}
int ProbeOffset(OffsetKey key, std::source_location) noexcept {
    return s2sdk::GetGameConfigOffset(1, plg::string(key.name().data(), key.name().size()));
}
void MissingSchema(std::string_view, std::string_view, std::source_location) noexcept {}
int ProbeSchemaOffset(std::string_view className, std::string_view field, bool, std::source_location) noexcept {
    return s2sdk::GetSchemaOffset(plg::string(className.data(), className.size()), plg::string(field.data(), field.size()));
}
void* EntityFromHandle(std::int32_t handle) noexcept {
    if (handle == kPawnHandle && g_pawnValid) { return &g_pawn; }
    return handle == kWeaponHandle ? &g_weapon : nullptr;
}
std::int32_t HandleFromEntity(void* entity) noexcept {
    if (entity == &g_pawn) { return kPawnHandle; }
    return entity == &g_weapon ? kWeaponHandle : -1;
}
bool IsPlayerPawn(std::int32_t handle) noexcept { return handle == kPawnHandle && g_pawnValid; }

} // namespace funrounds::native::detail

int main() {
    __s2sdk_GetMaxClients = MaxClients;
    __s2sdk_IsClientInGame = InGame;
    __s2sdk_GetClientPawn = Pawn;
    __s2sdk_PlayerSlotToEntHandle = SlotController;
    __s2sdk_IsValidEntHandle = ValidHandle;
    __s2sdk_GetSchemaOffset = SchemaOffset;
    __s2sdk_GetGameConfigOffset = ConfigOffset;
    __s2sdk_GetEntSchema2 = Schema;
    __s2sdk_GetEntSchemaEnt2 = SchemaHandle;
    __s2sdk_GetEntityClassname = Classname;
    __s2sdk_GetClientWeapons = Weapons;

    using namespace funrounds::native::detail;
    // Healthshot ownership has its own controller-schema lookup; it must not
    // depend on UseTarget metadata having been initialized first.
    Require(g_useTarget.committedTargetOffset == -1 && g_useTarget.schemaCount == 0);
    for (const auto ownerSlot : {2, 5}) {
        g_controller = 100 + ownerSlot;
        std::int32_t healthshotPawn = -1;
        std::int32_t healthshotWeapon = -1;
        g_inventorySlots = 0;
        Require(ResolveHealthshotOwner(&g_weapon, &g_pawn, healthshotPawn, healthshotWeapon));
        Require(healthshotPawn == kPawnHandle && healthshotWeapon == kWeaponHandle);
        Require(g_inventorySlots == (std::uint32_t{1} << ownerSlot));
    }
    Require(g_useTarget.committedTargetOffset == -1 && g_useTarget.schemaCount == 0);

    for (const auto ownerSlot : {2, 5}) {
        g_controller = 100 + ownerSlot;
        std::int32_t pawn = -1;
        std::int32_t slot = -1;
        std::int32_t weapon = -1;
        Require(ResolveUseServiceOwner(&g_services, pawn, slot));
        Require(pawn == kPawnHandle && slot == ownerSlot);
        g_inventorySlots = 0;
        Require(ResolveHealthshotOwner(&g_weapon, &g_pawn, pawn, weapon));
        Require(pawn == kPawnHandle && weapon == kWeaponHandle);
        Require(g_inventorySlots == (std::uint32_t{1} << ownerSlot));
    }

    // Closing a UseTarget state warmed by the owner resolver clears its cache;
    // a subsequent healthshot lookup must still resolve independently.
    Require(g_useTarget.committedTargetOffset >= 0 && g_useTarget.schemaCount > 0);
    Require(RemoveUseTargetHook());
    Require(g_useTarget.committedTargetOffset == -1 && g_useTarget.schemaCount == 0);
    g_controller = 105;
    std::int32_t healthshotPawnAfterClose = -1;
    std::int32_t healthshotWeaponAfterClose = -1;
    g_inventorySlots = 0;
    Require(ResolveHealthshotOwner(&g_weapon, &g_pawn, healthshotPawnAfterClose, healthshotWeaponAfterClose));
    Require(healthshotPawnAfterClose == kPawnHandle && healthshotWeaponAfterClose == kWeaponHandle);
    Require(g_inventorySlots == (std::uint32_t{1} << 5));
    Require(g_useTarget.committedTargetOffset == -1 && g_useTarget.schemaCount == 0);

    g_controller = -1;
    CheckRejected();
    g_controller = 107; // A stale third controller owns neither of the candidate slots.
    CheckRejected();
    g_controller = 102;
    g_controllerValid = false;
    CheckRejected();
    g_controllerValid = true;
    Require(RemoveUseTargetHook()); // Reset startup metadata before simulating absent schema.
    g_schemaAvailable = false;
    CheckRejected();
    g_schemaAvailable = true;
    g_pawnValid = false;
    CheckRejected();
    g_pawnValid = true;
    g_serviceMatches = false;
    std::int32_t pawn = -1;
    std::int32_t slot = -1;
    std::int32_t weapon = -1;
    Require(!ResolveUseServiceOwner(&g_services, pawn, slot));
    g_serviceMatches = true;
    g_weaponOwned = false;
    Require(!ResolveHealthshotOwner(&g_weapon, &g_pawn, pawn, weapon));
    Require(!ResolveHealthshotOwner(&g_services, &g_pawn, pawn, weapon));

    // Verify CPP-09 subtick word-2 (ButtonStateGroup::Scroll) button OR in UseButtonDown.
    static std::uint64_t g_testButtons[3]{};
    __s2sdk_GetClientButtons = [](std::int32_t, std::int32_t group) {
        return (group >= 0 && group < 3) ? g_testButtons[group] : std::uint64_t{0};
    };
    g_testButtons[0] = 0;
    g_testButtons[2] = 0;
    Require(!UseButtonDown(2));
    g_testButtons[2] = kInUseButton;
    Require(UseButtonDown(2));
    g_testButtons[0] = kInUseButton;
    g_testButtons[2] = 0;
    Require(UseButtonDown(2));
    g_testButtons[0] = 0;

    // Verify CPP-10 (failed Install*Hook must not latch owner) and CPP-05 (deferred detach).
    static std::set<void*> activeDetours;
    static std::map<std::pair<void*, polyhook::CallbackType>, std::set<polyhook::CallbackHandler>> activeCallbacks;
    static int dummyUseSig{};
    static int dummyHsCanUseSig{};
    static int dummyHsEffectSig{};
    static bool failDetourInstall = true;
    static bool reentrantUnhookOk{};
    __s2sdk_EntHandleToEntPointer = funrounds::native::detail::EntityFromHandle;
    __s2sdk_EntPointerToEntHandle = funrounds::native::detail::HandleFromEntity;
    __polyhook_HookDetour = [](void* addr, polyhook::DataType, const plg::vector<polyhook::DataType>&,
                               std::int32_t, const plg::string&) -> void* {
        if (failDetourInstall) return nullptr;
        activeDetours.insert(addr);
        return addr;
    };
    __polyhook_FindDetour = [](void* addr) -> void* { return activeDetours.contains(addr) ? addr : nullptr; };
    __polyhook_AddCallback = [](void* handle, polyhook::CallbackType phase, polyhook::CallbackHandler cb) {
        activeCallbacks[{handle, phase}].insert(cb);
        return true;
    };
    __polyhook_IsCallbackRegistered = [](void* handle, polyhook::CallbackType phase, polyhook::CallbackHandler cb) {
        const auto it = activeCallbacks.find({handle, phase});
        return it != activeCallbacks.end() && it->second.contains(cb);
    };
    __polyhook_AreCallbacksRegistered = [](void* handle) {
        for (const auto& [key, cbs] : activeCallbacks) {
            if (key.first == handle && !cbs.empty()) return true;
        }
        return false;
    };
    __polyhook_RemoveCallback = [](void* handle, polyhook::CallbackType phase, polyhook::CallbackHandler cb) {
        if (handle == &dummyUseSig) {
            Require(g_useTargetDispatchDepth.load(std::memory_order_acquire) == 0);
        }
        const auto it = activeCallbacks.find({handle, phase});
        if (it == activeCallbacks.end()) return false;
        return it->second.erase(cb) != 0;
    };
    __polyhook_UnhookDetour = [](void* addr) {
        if (addr == &dummyUseSig) {
            Require(g_useTargetDispatchDepth.load(std::memory_order_acquire) == 0);
        }
        return activeDetours.erase(addr) != 0;
    };
    __polyhook_GetArgumentPointer = [](void* args, std::uint64_t) { return args; };
    __polyhook_GetArgumentFloat = [](void*, std::uint64_t) { return 0.0f; };
    __polyhook_GetArgumentInt32 = [](void*, std::uint64_t) { return 0; };
    __polyhook_GetReturnPointer = [](void*) -> void* { return nullptr; };
    __polyhook_SetReturnBool = [](void*, bool) {};
    __s2sdk_GetGameConfigSignature = [](s2sdk::ConfigId, const plg::string& name) -> void* {
        if (name == "OuterUseTargetSelector") return &dummyUseSig;
        if (name == "HealthshotCanUse") return &dummyHsCanUseSig;
        if (name == "HealthshotSuccessEffect") return &dummyHsEffectSig;
        return nullptr;
    };
    __s2sdk_IsEntityPlayerPawn = [](std::int32_t handle) { return handle == kPawnHandle; };

    auto useTargetA = +[](std::int32_t, std::int32_t, bool) {};
    auto useTargetB = +[](std::int32_t, std::int32_t, bool) {};
    auto hsCanUseA = +[](std::int32_t, std::int32_t) -> std::int32_t { return 0; };
    auto hsEffectA = +[](std::int32_t, std::int32_t) {};
    auto hsCanUseB = +[](std::int32_t, std::int32_t) -> std::int32_t { return 1; };
    auto hsEffectB = +[](std::int32_t, std::int32_t) {};
    Require(!funrounds::native::detail::HookUseTarget(useTargetA));
    Require(g_useTarget.owner == nullptr);
    Require(!funrounds::native::detail::HookHealthshot(hsCanUseA, hsEffectA));
    Require(g_healthshot.canUseOwner == nullptr && g_healthshot.effectOwner == nullptr);
    failDetourInstall = false;

    g_controller = 102;
    g_controllerValid = true;
    g_pawnValid = true;
    g_serviceMatches = true;
    g_weaponOwned = true;
    static UseTargetCallback activeUseTargetCb = nullptr;
    activeUseTargetCb = +[](std::int32_t, std::int32_t, bool) {
        reentrantUnhookOk = funrounds::native::detail::UnhookUseTarget(activeUseTargetCb);
        Require(activeDetours.contains(&dummyUseSig));
    };
    Require(funrounds::native::detail::HookUseTarget(activeUseTargetCb));
    int fakeReturn{};
    (void)UseTargetPost(nullptr, &g_services, 2, &fakeReturn, polyhook::CallbackType::Post);
    Require(reentrantUnhookOk && activeDetours.contains(&dummyUseSig));
    FlushDeferredInteractionDetaches();
    Require(!activeDetours.contains(&dummyUseSig) && g_useTarget.owner == nullptr);
    Require(funrounds::native::detail::HookUseTarget(useTargetB) &&
            funrounds::native::detail::UnhookUseTarget(useTargetB) && !activeDetours.contains(&dummyUseSig));
    // Verify ShutdownInteractions clears owner even when UseTarget detach is deferred.
    static bool shutdownInCallback = false;
    activeUseTargetCb = +[](std::int32_t, std::int32_t, bool) {
        funrounds::native::detail::ShutdownInteractions();
        shutdownInCallback = true;
    };
    Require(funrounds::native::detail::HookUseTarget(activeUseTargetCb));
    (void)UseTargetPost(nullptr, &g_services, 2, &fakeReturn, polyhook::CallbackType::Post);
    Require(shutdownInCallback && g_useTarget.owner == nullptr && activeDetours.contains(&dummyUseSig));
    FlushDeferredInteractionDetaches();
    Require(!activeDetours.contains(&dummyUseSig) && g_useTarget.owner == nullptr);

    // Verify second healthshot owner is also not blocked after earlier failure.
    Require(funrounds::native::detail::HookHealthshot(hsCanUseB, hsEffectB) &&
            funrounds::native::detail::UnhookHealthshot(hsCanUseB, hsEffectB) && activeDetours.empty());
    std::cout << "production interaction owner resolvers passed\n";
}
