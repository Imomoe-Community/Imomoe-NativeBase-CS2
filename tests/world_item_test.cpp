// Copyright (C) 2026 Mai Ooizumi
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "world_item.cpp"

#include <cstdlib>
#include <iostream>
#include <map>
#include <string>

namespace plg {
decltype(Log) Log = [](std::string_view, Severity, const source_location&) {};
decltype(BeginZone) BeginZone = [](std::string_view, const source_location&) -> zone { return 0; };
decltype(EndZone) EndZone = nullptr;
} // namespace plg

namespace {
constexpr std::uint32_t kKnifeType = 0;
constexpr std::uint32_t kRifleType = 3;
constexpr std::uint32_t kGrenadeType = 9;

struct FakeItem {
    std::int32_t handle{};
    std::uint16_t definition{};
    std::string classname;
    std::uint32_t weaponType{};
    std::int32_t owner{-1};
    bool primed{};
};

int g_economySentinel{};
std::map<std::string, std::uint16_t, std::less<>> g_defByName;
std::map<std::uint16_t, std::string> g_classByDef;
std::map<std::string, int, std::less<>> g_defLookups;
std::map<std::int32_t, FakeItem> g_entities;
std::int32_t g_nextHandle{100};
int g_createCalls{};
int g_removeCalls{};
int g_primeCalls{};
std::uint32_t g_spawnWeaponTypeOverride{};
bool g_overrideSpawnWeaponType{};
std::int32_t g_spawnOwnerOverride{-1};
std::uint16_t g_spawnDefOverride{};
bool g_allowEngine{};

void Check(bool condition, const char* message) {
    if (!condition) {
        std::cerr << message << '\n';
        std::exit(1);
    }
}

void ResetWorld() {
    g_entities.clear();
    g_defLookups.clear();
    g_nextHandle = 100;
    g_createCalls = 0;
    g_removeCalls = 0;
    g_primeCalls = 0;
    g_overrideSpawnWeaponType = false;
    g_spawnOwnerOverride = -1;
    g_spawnDefOverride = 0;
    g_allowEngine = false;
    g_defByName = {
        {"weapon_smokegrenade", 45},
        {"weapon_molotov", 46},
        {"weapon_incgrenade", 48},
        {"weapon_hegrenade", 44},
        {"weapon_flashbang", 43},
        {"weapon_decoy", 47},
    };
    g_classByDef = {
        {7, "weapon_ak47"},
        {42, "weapon_knife"},
        {43, "weapon_flashbang"},
        {44, "weapon_hegrenade"},
        {45, "weapon_smokegrenade"},
        {46, "weapon_molotov"},
        {47, "weapon_decoy"},
        {48, "weapon_incgrenade"},
        {59, "weapon_knife_t"},
        {500, "weapon_knife"},
        {526, "weapon_knife"},
        {599, "weapon_knife"},
    };
}

void* FakeCreate(void* economy, std::uint32_t def, const Vector&, const QAngle&) {
    Check(economy == &g_economySentinel, "unexpected economy pointer");
    ++g_createCalls;
    const auto handle = g_nextHandle++;
    const auto it = g_classByDef.find(static_cast<std::uint16_t>(def));
    const std::string classname = it == g_classByDef.end() ? std::string{} : it->second;
    const bool isKnife = funrounds::native::detail::IsKnifeClassname(classname);
    const std::uint32_t defaultType = isKnife ? kKnifeType : (classname.starts_with("weapon_") ? kGrenadeType : kRifleType);
    FakeItem item{
        .handle = handle,
        .definition = g_spawnDefOverride ? g_spawnDefOverride : static_cast<std::uint16_t>(def),
        .classname = classname,
        .weaponType = g_overrideSpawnWeaponType ? g_spawnWeaponTypeOverride : defaultType,
        .owner = g_spawnOwnerOverride,
        .primed = false,
    };
    auto [inserted, ok] = g_entities.emplace(handle, std::move(item));
    Check(ok, "duplicate fake entity handle");
    return &inserted->second;
}

void FakePrime(void* entity) {
    ++g_primeCalls;
    static_cast<FakeItem*>(entity)->primed = true;
}

void InstallStubs() {
    __s2sdk_GetItemDefinitionByName = [](const plg::string& name) -> std::uint16_t {
        const std::string key(name.data(), name.size());
        ++g_defLookups[key];
        const auto it = g_defByName.find(key);
        return it == g_defByName.end() ? 0 : it->second;
    };
    __s2sdk_GetItemDefinitionClassName = [](std::uint16_t def) -> plg::string {
        const auto it = g_classByDef.find(def);
        return it == g_classByDef.end() ? plg::string{} : plg::string(it->second);
    };
    __s2sdk_GetEntityClassname = [](std::int32_t handle) -> plg::string {
        const auto it = g_entities.find(handle);
        return it == g_entities.end() ? plg::string{} : plg::string(it->second.classname);
    };
    __s2sdk_GetEntityOwner = [](std::int32_t handle) -> std::int32_t {
        const auto it = g_entities.find(handle);
        return it == g_entities.end() ? -1 : it->second.owner;
    };
    __s2sdk_GetWeaponItemDefinition = [](std::int32_t handle) -> s2sdk::WeaponDefIndex {
        const auto it = g_entities.find(handle);
        return it == g_entities.end() ? s2sdk::WeaponDefIndex::Invalid : static_cast<s2sdk::WeaponDefIndex>(it->second.definition);
    };
    __s2sdk_GetWeaponVData = [](std::int32_t handle) -> void* {
        const auto it = g_entities.find(handle);
        return it == g_entities.end() ? nullptr : &it->second.weaponType;
    };
    __s2sdk_RemoveEntity = [](std::int32_t handle) {
        ++g_removeCalls;
        g_entities.erase(handle);
    };
}

void SeedResolvedItem() {
    auto& item = funrounds::native::detail::g_item;
    item = {};
    item.create = FakeCreate;
    item.economy = &g_economySentinel;
    item.primeAmmo = FakePrime;
    item.weaponType = {0, sizeof(std::uint32_t)};
    item.knifeType = kKnifeType;
    item.grenadeType = kGrenadeType;
}
} // namespace

namespace funrounds::native::detail {
bool EnsureEngine() { return g_allowEngine; }
void* ProbeSignature(SignatureKey, std::source_location) noexcept { return nullptr; }
int ProbeOffset(OffsetKey, std::source_location) noexcept { return -1; }
void InvalidGamedata(std::string_view, std::source_location) noexcept {}
bool ResolveSchemaField(const char*, const char*, std::size_t size, SchemaField& field, std::source_location) noexcept {
    field = {0, size};
    return true;
}
bool ResolveWeaponType(std::string_view name, std::uint32_t& out, std::source_location) noexcept {
    if (name == "WEAPONTYPE_KNIFE") {
        out = kKnifeType;
        return true;
    }
    if (name == "WEAPONTYPE_GRENADE") {
        out = kGrenadeType;
        return true;
    }
    return false;
}
bool FirearmTypes::resolve() { return false; }
void* EntityFromHandle(std::int32_t handle) noexcept {
    const auto it = g_entities.find(handle);
    return it == g_entities.end() ? nullptr : &it->second;
}
std::int32_t HandleFromEntity(void* entity) noexcept {
    return entity ? static_cast<FakeItem*>(entity)->handle : -1;
}
bool IsPlayerPawn(std::int32_t) noexcept { return false; }
bool HasNativeWeaponCommand() noexcept { return false; }
std::int32_t NativeWeaponCommandSlot(std::int32_t) noexcept { return -1; }
bool TraceWorldShotContact(std::int32_t, const Vector&, const Vector&, WorldShotContact&) noexcept { return false; }
} // namespace funrounds::native::detail

int main() {
    using namespace funrounds::native;
    using namespace funrounds::native::detail;

    ResetWorld();
    InstallStubs();
    SeedResolvedItem();

    const plg::vec3 pos{1.0f, 2.0f, 3.0f};
    // Dynamic econ resolution admits CT, T, existing skin knives, and future knife IDs.
    for (const std::uint16_t def : {std::uint16_t{42}, std::uint16_t{59}, std::uint16_t{500}, std::uint16_t{526}, std::uint16_t{599}}) {
        const auto handle = CreateWorldItem(def, pos, false);
        Check(handle != -1, "expected knife definition to spawn");
        Check(g_entities.contains(handle) && !g_entities[handle].primed, "knife should exist without grenade priming");
    }
    Check(g_createCalls == 5 && g_removeCalls == 0 && g_primeCalls == 0, "unexpected knife spawn counters");

    // Pre-spawn rejections never touch the econ factory.
    Check(CreateWorldItem(0, pos, false) == -1, "def 0 must be rejected");
    Check(CreateWorldItem(7, pos, false) == -1, "weapon_ak47 must be rejected as knife");
    Check(CreateWorldItem(999, pos, false) == -1, "unknown def with empty econ class must be rejected");
    Check(g_createCalls == 5, "pre-spawn knife rejections must not invoke factory");

    // Post-spawn validation removes mismatched weaponType, owner, or def index.
    g_overrideSpawnWeaponType = true;
    g_spawnWeaponTypeOverride = kRifleType;
    Check(CreateWorldItem(500, pos, false) == -1, "mismatched VData weapon type must fail");
    g_overrideSpawnWeaponType = false;

    g_spawnOwnerOverride = 5;
    Check(CreateWorldItem(500, pos, false) == -1, "owned spawned item must fail");
    g_spawnOwnerOverride = -1;

    g_spawnDefOverride = 501;
    Check(CreateWorldItem(500, pos, false) == -1, "mismatched spawned def index must fail");
    g_spawnDefOverride = 0;
    Check(g_removeCalls == 3, "post-spawn rejections must remove spawned entities");

    // Primed HE grenade resolves dynamically and rejects non-HE defs pre-spawn.
    Check(CreateWorldItem(43, pos, true) == -1, "flashbang must be rejected when primeGrenadeAmmo=true");
    Check(CreateWorldItem(44, pos, true) != -1, "HE grenade must spawn and prime");
    Check(g_primeCalls == 1 && g_defLookups["weapon_hegrenade"] == 1, "HE definition should be resolved and cached");

    // CreateGrenadeDud resolves all six kinds and caches lookups.
    for (int kind = 1; kind <= 6; ++kind) {
        const auto handle = CreateGrenadeDud(kind, pos);
        Check(handle != -1, "expected grenade dud to spawn");
        Check(g_entities[handle].primed, "grenade dud must be primed");
    }
    Check(CreateGrenadeDud(static_cast<int>(grenade::Kind::He), pos) != -1, "cached HE dud should spawn");
    Check(g_defLookups["weapon_hegrenade"] == 1, "HE definition lookup must stay cached");
    Check(CreateGrenadeDud(0, pos) == -1 && CreateGrenadeDud(7, pos) == -1, "invalid grenade kind must fail");

    // Shutdown clears cached grenade definitions and factory state.
    Check(ShutdownWorldItem(), "ShutdownWorldItem failed");
    Check(CreateWorldItem(42, pos, false) == -1, "CreateWorldItem must fail closed after shutdown");
    SeedResolvedItem();
    g_defByName["weapon_smokegrenade"] = 0;
    Check(CreateGrenadeDud(static_cast<int>(grenade::Kind::Smoke), pos) == -1,
          "zero definition from economy must fail closed after shutdown cleared cache");
    Check(g_defLookups["weapon_smokegrenade"] == 2, "shutdown must clear grenade definition cache");

    // ShutdownWorldItem still unhooks FireBullets user message if bullet_impact unhook fails,
    // and treats EventHookError::NotActive as clean.
    static int g_unhookEventCalls{};
    static int g_unhookMessageCalls{};
    static s2sdk::EventHookError g_unhookEventResult = s2sdk::EventHookError::Okay;
    __s2sdk_UnhookEvent = [](const plg::string&, s2sdk::EventCallback, s2sdk::HookMode) {
        ++g_unhookEventCalls;
        return g_unhookEventResult;
    };
    __s2sdk_UnhookUserMessage = [](std::int16_t, s2sdk::UserMessageCallback, s2sdk::HookMode) {
        ++g_unhookMessageCalls;
        return true;
    };
    g_impactHooked = true;
    g_fireBulletsMessage = 452;
    g_unhookEventResult = s2sdk::EventHookError::NotActive;
    Check(ShutdownWorldItem(), "EventHookError::NotActive must be treated as clean");
    Check(g_unhookEventCalls == 1 && g_unhookMessageCalls == 1 && g_fireBulletsMessage == 0,
          "NotActive shutdown must unhook both event and user message");

    SeedResolvedItem();
    g_impactHooked = true;
    g_fireBulletsMessage = 452;
    g_unhookEventResult = s2sdk::EventHookError::InvalidEvent;
    Check(!ShutdownWorldItem(), "failed UnhookEvent must report unclean shutdown");
    Check(g_unhookEventCalls == 2 && g_unhookMessageCalls == 2 && g_fireBulletsMessage == 0,
          "failed UnhookEvent must still unhook FireBullets user message");
    return 0;
}
