// Copyright (C) 2026 Mai Ooizumi
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "c4_access.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <thread>
#include <unordered_map>
#include <unordered_set>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#else
#include <sys/mman.h>
#include <unistd.h>
#endif

#include <plugin_export.h>
#include <polyhook/polyhook.hpp>

#include "c4_access_policy.hpp"
#include "detour_slot.hpp"
#include "engine.hpp"

namespace funrounds::native::detail {
namespace {

using enum polyhook::CallbackType;
using enum polyhook::DataType;
using enum polyhook::ResultType;
using Args = polyhook::ParametersHandle;

constexpr std::uint8_t kT = 2;
constexpr std::uint8_t kCt = 3;

struct Hook {
    SignatureKey signature;
    polyhook::CallbackType type;
    polyhook::CallbackHandler callback;
    polyhook::CallbackHandler preCallback{};
    void* entry{};
    polyhook::HookHandle handle{};

    bool install(polyhook::DataType result, const plg::vector<polyhook::DataType>& arguments) {
        void* const target = entry ? entry : ProbeSignature(signature);
        DetourSlot slot(entry, handle);
        return slot.Acquire(target, [&] { return polyhook::HookDetour(target, result, arguments, -1, signature.name().data()); }) &&
               slot.Add(type, callback) &&
               (!preCallback || slot.Add(Pre, preCallback));
    }

    bool remove() {
        DetourSlot slot(entry, handle);
        return (!preCallback || slot.Remove(Pre, preCallback)) && slot.Remove(type, callback) && slot.Release();
    }
};

// The displaced CMP sets ZF for the already-verified native C4 branch. The
// typed hooks above it own team admission; all other engine checks stay intact.
struct TeamCompare {
    SignatureKey signature;
    OffsetKey widthKey;
    std::uint8_t* address{};
    std::array<std::uint8_t, 8> original{};
    std::array<std::uint8_t, 8> equal{};
    std::size_t width{};
    bool applied{};
    bool protectionPending{};
#if defined(_WIN32)
    DWORD protection{};
#endif

    bool resolve(SchemaField team) {
        if (address) {
            return true;
        }
        auto* site = static_cast<std::uint8_t*>(ProbeSignature(signature));
        const auto length = ProbeOffset(widthKey);
        if (!site || length < 0) return false;
        if (length != 7 && length != 8) {
            InvalidGamedata(widthKey.name());
            return false;
        }
        std::int32_t displacement{};
        std::memcpy(&displacement, site + length - 5, sizeof(displacement));
        if (displacement != team.offset || site[length - 1] != kCt) {
            InvalidGamedata(signature.name());
            return false;
        }
        address = site;
        width = static_cast<std::size_t>(length);
        std::memcpy(original.data(), site, width);
        equal.fill(0x90); // NOP padding preserves the following branch location.
        equal[0] = 0x38; // CMP AL, AL, without changing a general-purpose register.
        equal[1] = 0xC0;
        return true;
    }

    bool set(bool desired) {
        if (desired == applied && !protectionPending) {
            return true;
        }
        if (!address) {
            return false;
        }
        const auto& before = applied ? equal : original;
        if (std::memcmp(address, before.data(), width) != 0) {
            return false;
        }
#if defined(_WIN32)
        DWORD previous{};
        if (!VirtualProtect(address, width, PAGE_EXECUTE_READWRITE, &previous)) {
            return false;
        }
        if (!protectionPending) {
            protection = previous;
        }
#else
        const auto pageSize = sysconf(_SC_PAGESIZE);
        if (pageSize <= 0) {
            return false;
        }
        const auto pageBytes = static_cast<std::uintptr_t>(pageSize);
        const auto begin = reinterpret_cast<std::uintptr_t>(address);
        auto* page = reinterpret_cast<void*>(begin - begin % pageBytes);
        const auto bytes = pageBytes * (1 + (begin % pageBytes + width - 1) / pageBytes);
        if (mprotect(page, bytes, PROT_READ | PROT_WRITE | PROT_EXEC) != 0) {
            return false;
        }
#endif
        protectionPending = true;
        std::memcpy(address, (desired ? equal : original).data(), width);
        applied = desired;
#if defined(_WIN32)
        const bool flushed = FlushInstructionCache(GetCurrentProcess(), address, width) != 0;
        protectionPending = VirtualProtect(address, width, protection, &previous) == 0;
        return flushed && !protectionPending;
#else
        __builtin___clear_cache(reinterpret_cast<char*>(address), reinterpret_cast<char*>(address + width));
        protectionPending = mprotect(page, bytes, PROT_READ | PROT_EXEC) != 0;
        return !protectionPending;
#endif
    }
};

using DefuserPickupCallback = bool (*)(std::int32_t defuserHandle, std::int32_t pawnHandle,
                                       std::int32_t controllerHandle, std::int32_t slot);
using GiveDefuserFn = void (*)(void* itemServices, bool fromPickup);

SchemaField g_team{};
SchemaField g_owner{};
SchemaField g_controller{};
SchemaField g_itemServices{};
SchemaField g_hasDefuser{};
SchemaField g_mapHasBombTarget{};
GiveDefuserFn g_giveDefuser{};
bool g_plantBlocked{};
std::unordered_map<std::int32_t, std::uint8_t> g_plantingTeams;
std::unordered_set<std::int32_t> g_consumedDefusers;
DefuserPickupCallback g_defuserOwner{};
DefuserPickupCallback g_defuserCallback{};
std::thread::id g_defuseGameThread{};
std::thread::id g_defuserGameThread{};
thread_local bool g_inDefuserPickup{};
thread_local SelectBombTargetScope g_selectBombTarget{};

std::uint8_t Team(const void* pawn) noexcept {
    return pawn ? *(static_cast<const std::uint8_t*>(pawn) + g_team.offset) : 0;
}

bool Admits(void* bomb, void* pawn) {
    const auto team = Team(pawn);
    const auto found = g_plantingTeams.find(HandleFromEntity(bomb));
    if (found == g_plantingTeams.end()) {
        return team == kCt; // Map-created or already-planted C4 retains stock admission.
    }
    return team == kT || (team == kCt && found->second == kT);
}

polyhook::ResultType CapturePlant(polyhook::HookHandle, Args args, std::int32_t,
                                polyhook::ReturnHandle result, polyhook::CallbackType) noexcept {
    try {
        auto* bomb = polyhook::GetReturn<void*>(result);
        const auto handle = HandleFromEntity(bomb);
        const auto team = Team(polyhook::GetArgument<void*>(args, 1));
        if (handle != -1 && (team == kT || team == kCt)) {
            std::erase_if(g_plantingTeams, [](const auto& entry) { return !EntityFromHandle(entry.first); });
            g_plantingTeams.insert_or_assign(handle, team);
        }
    } catch (...) {
        // A factory failure leaves the native C4 rule in place for that entity.
    }
    return Ignored;
}

polyhook::ResultType SelectPre(polyhook::HookHandle, Args args, std::int32_t,
                               polyhook::ReturnHandle, polyhook::CallbackType) noexcept {
    if (std::this_thread::get_id() != g_defuseGameThread) {
        return Ignored;
    }
    try {
        if (g_selectBombTarget.active) {
            std::uint8_t ignored{};
            (void)g_selectBombTarget.Enter(nullptr, ignored);
            return Ignored;
        }
        if (g_plantingTeams.empty()) {
            return Ignored;
        }
        auto* candidate = polyhook::GetArgument<void*>(args, 1);
        void* const rules = s2sdk::GetGameRules();
        if (!candidate || !rules) {
            return Ignored;
        }
        std::uint8_t flag{};
        std::memcpy(&flag, static_cast<const std::byte*>(rules) + g_mapHasBombTarget.offset, sizeof(flag));
        if (flag != 0) {
            return Ignored;
        }
        const auto handle = HandleFromEntity(candidate);
        if (!g_plantingTeams.contains(handle) || s2sdk::GetEntityClassname(handle) != "planted_c4") {
            return Ignored;
        }
        if (g_selectBombTarget.Enter(rules, flag)) {
            constexpr std::uint8_t kOne = 1;
            std::memcpy(static_cast<std::byte*>(rules) + g_mapHasBombTarget.offset, &kOne, sizeof(kOne));
        }
    } catch (...) {
    }
    return Ignored;
}

polyhook::ResultType SelectPost(polyhook::HookHandle, Args args, std::int32_t,
                                polyhook::ReturnHandle result, polyhook::CallbackType) noexcept {
    void* restoreRules{};
    std::uint8_t restoreValue{};
    try {
        if (g_selectBombTarget.Leave(s2sdk::GetGameRules(), restoreRules, restoreValue)) {
            std::memcpy(static_cast<std::byte*>(restoreRules) + g_mapHasBombTarget.offset, &restoreValue, sizeof(restoreValue));
        }
    } catch (...) {
        g_selectBombTarget = {};
    }
    try {
        if (!polyhook::GetReturn<bool>(result)) {
            return Ignored;
        }
        auto* candidate = polyhook::GetArgument<void*>(args, 1);
        if (s2sdk::GetEntityClassname(HandleFromEntity(candidate)) != "planted_c4") {
            return Ignored; // This selector also handles hostages.
        }
        // The first word of the output is the selected entity. Leave native
        // hint/position metadata untouched, including on a continuation check.
        auto** selected = polyhook::GetArgument<void**>(args, 2);
        if (selected && *selected == candidate && !Admits(candidate, polyhook::GetArgument<void*>(args, 0))) {
            *selected = nullptr;
        }
    } catch (...) {
    }
    return Ignored;
}

polyhook::ResultType BeginPre(polyhook::HookHandle, Args args, std::int32_t,
                            polyhook::ReturnHandle, polyhook::CallbackType) noexcept {
    try {
        auto* bomb = polyhook::GetArgument<void*>(args, 0);
#if defined(_WIN32)
        const auto* use = polyhook::GetArgument<void**>(args, 1);
        auto* pawn = use ? *use : nullptr;
#else
        auto* pawn = polyhook::GetArgument<void*>(args, 1);
#endif
        return Admits(bomb, pawn) ? Ignored : Supercede;
    } catch (...) {
        return Supercede;
    }
}

polyhook::ResultType PlantPre(polyhook::HookHandle, Args args, std::int32_t,
                            polyhook::ReturnHandle, polyhook::CallbackType) noexcept {
    if (!g_plantBlocked) {
        return Ignored;
    }
    try {
        auto* weapon = polyhook::GetArgument<void*>(args, 0);
        if (!weapon) {
            return Ignored;
        }
        std::int32_t owner{};
        std::memcpy(&owner, static_cast<const std::byte*>(weapon) + g_owner.offset, sizeof(owner));
        return IsPlayerPawn(owner) ? Supercede : Ignored;
    } catch (...) {
        return Ignored;
    }
}

polyhook::ResultType DefuserTouchPost(polyhook::HookHandle, Args args, std::int32_t,
                                      polyhook::ReturnHandle, polyhook::CallbackType) noexcept {
    if (g_inDefuserPickup || !g_defuserCallback || !g_giveDefuser ||
        std::this_thread::get_id() != g_defuserGameThread) {
        return Ignored;
    }
    try {
        auto* defuser = polyhook::GetArgument<void*>(args, 0);
        auto* other = static_cast<std::byte*>(polyhook::GetArgument<void*>(args, 1));
        if (!defuser || !other) return Ignored;
        const auto defuserHandle = HandleFromEntity(defuser);
        if (defuserHandle == -1 || EntityFromHandle(defuserHandle) != defuser) return Ignored;
        if (g_consumedDefusers.contains(defuserHandle)) return Ignored;
        if (!IsDefuserEntityClassname(s2sdk::GetEntityClassname(defuserHandle))) return Ignored;
        std::int32_t slot{}, pawnHandle{}, controllerHandle{};
        if (!ResolvePlayerIdentity(other, g_controller, slot, pawnHandle, controllerHandle) ||
            !s2sdk::IsClientAlive(slot) || Team(other) == kCt) {
            return Ignored;
        }
        void* itemServices{};
        std::memcpy(&itemServices, other + g_itemServices.offset, sizeof(itemServices));
        if (!itemServices) return Ignored;
        bool hasDefuser{};
        std::memcpy(&hasDefuser, static_cast<const std::byte*>(itemServices) + g_hasDefuser.offset, sizeof(hasDefuser));
        if (hasDefuser) return Ignored;
        g_inDefuserPickup = true;
        bool allow = false;
        try {
            allow = g_defuserCallback(defuserHandle, pawnHandle, controllerHandle, slot);
        } catch (...) {
            allow = false;
        }
        if (allow) {
            void* const liveDefuser = EntityFromHandle(defuserHandle);
            auto* const livePawn = static_cast<std::byte*>(EntityFromHandle(pawnHandle));
            std::int32_t liveSlot{}, livePawnHandle{}, liveControllerHandle{};
            if (liveDefuser == defuser && livePawn == other &&
                !g_consumedDefusers.contains(defuserHandle) &&
                IsDefuserEntityClassname(s2sdk::GetEntityClassname(defuserHandle)) &&
                ResolvePlayerIdentity(livePawn, g_controller, liveSlot, livePawnHandle, liveControllerHandle) &&
                liveSlot == slot && livePawnHandle == pawnHandle && liveControllerHandle == controllerHandle &&
                s2sdk::IsClientAlive(slot) && Team(livePawn) != kCt) {
                void* liveItemServices{};
                std::memcpy(&liveItemServices, livePawn + g_itemServices.offset, sizeof(liveItemServices));
                bool liveHasDefuser{};
                if (liveItemServices) {
                    std::memcpy(&liveHasDefuser, static_cast<const std::byte*>(liveItemServices) + g_hasDefuser.offset,
                                sizeof(liveHasDefuser));
                }
                if (liveItemServices && !liveHasDefuser) {
                    std::erase_if(g_consumedDefusers, [](std::int32_t handle) { return !EntityFromHandle(handle); });
                    g_consumedDefusers.insert(defuserHandle);
                    g_giveDefuser(liveItemServices, true);
                    if (EntityFromHandle(defuserHandle) == defuser) {
                        s2sdk::RemoveEntity(defuserHandle);
                    }
                }
            }
        }
        g_inDefuserPickup = false;
    } catch (...) {
        g_inDefuserPickup = false;
    }
    return Ignored;
}

Hook g_factory{SignatureKey{"FunRounds::C4Factory"}, Post, CapturePlant};
Hook g_select{SignatureKey{"FunRounds::C4DefuseSelect"}, Post, SelectPost, SelectPre};
Hook g_begin{SignatureKey{"FunRounds::C4DefuseBegin"}, Pre, BeginPre};
Hook g_plant{SignatureKey{"FunRounds::C4Plant"}, Pre, PlantPre};
Hook g_defuserTouch{SignatureKey{"FunRounds::DefuserTouch"}, Post, DefuserTouchPost};
TeamCompare g_selectCompare{SignatureKey{"FunRounds::C4DefuseSelectTeamCompare"}, OffsetKey{"FunRounds::C4DefuseSelectTeamCompare::Width"}};
TeamCompare g_beginCompare{SignatureKey{"FunRounds::C4DefuseBeginTeamCompare"}, OffsetKey{"FunRounds::C4DefuseBeginTeamCompare::Width"}};
bool g_defuseActive{};
bool g_defuserPickupActive{};
bool g_mapEndRegistered{};

void OnMapEnd() noexcept {
    g_plantingTeams.clear();
    g_consumedDefusers.clear();
}

void EnsureMapEndRegistered() {
    if (!g_mapEndRegistered) {
        s2sdk::OnMapEnd_Register(OnMapEnd);
        g_mapEndRegistered = true;
    }
}

void MaybeUnregisterMapEnd() {
    if (g_mapEndRegistered && !g_defuseActive && !g_defuserPickupActive) {
        s2sdk::OnMapEnd_Unregister(OnMapEnd);
        g_mapEndRegistered = false;
    }
}

bool HasHookImports() {
    return __polyhook_HookDetour && __polyhook_FindDetour && __polyhook_AddCallback &&
           __polyhook_RemoveCallback && __polyhook_IsCallbackRegistered &&
           __polyhook_AreCallbacksRegistered && __polyhook_UnhookDetour && __polyhook_GetArgumentPointer &&
           __s2sdk_OnMapEnd_Register && __s2sdk_OnMapEnd_Unregister;
}

bool StopDefuse() {
    if (g_selectBombTarget.active) {
        return false; // Cannot detach while m_bMapHasBombTarget is temporarily swapped.
    }
    const bool beginRestored = g_beginCompare.set(false);
    const bool selectRestored = g_selectCompare.set(false);
    if (!beginRestored || !selectRestored) {
        return false; // Keep admission hooks in place until both stock compares are back.
    }
    const bool beginRemoved = g_begin.remove();
    const bool selectRemoved = g_select.remove();
    const bool factoryRemoved = g_factory.remove();
    g_defuseActive = false;
    if (beginRemoved && selectRemoved && factoryRemoved) {
        g_plantingTeams.clear();
        MaybeUnregisterMapEnd();
        return true;
    }
    return false;
}

bool StopDefuserPickup() {
    if (g_inDefuserPickup) {
        return false;
    }
    g_defuserCallback = nullptr;
    const bool removed = g_defuserTouch.remove();
    if (removed) {
        g_defuserPickupActive = false;
        g_defuserOwner = nullptr;
        g_consumedDefusers.clear();
        MaybeUnregisterMapEnd();
    }
    return removed;
}

} // namespace

bool HasC4DefuseAccessSupport() {
    return HasHookImports() && __polyhook_GetReturnPointer && __polyhook_GetReturnBool &&
           __s2sdk_GetEntityClassname && __s2sdk_GetGameRules && EnsureEngine() &&
           ResolveSchemaField("CBaseEntity", "m_iTeamNum", sizeof(std::uint8_t), g_team) &&
           ResolveSchemaField("CCSGameRules", "m_bMapHasBombTarget", sizeof(std::uint8_t), g_mapHasBombTarget) &&
           g_selectCompare.resolve(g_team) && g_beginCompare.resolve(g_team) &&
           ProbeSignature(g_factory.signature) &&
           ProbeSignature(g_select.signature) &&
           ProbeSignature(g_begin.signature);
}

bool HasC4PlantBlockSupport() {
    return HasHookImports() && EnsureEngine() &&
           ResolveSchemaField("CBaseEntity", "m_hOwnerEntity", sizeof(std::int32_t), g_owner) &&
           ProbeSignature(g_plant.signature);
}

bool HasDefuserPickupAccessSupport() {
    if (!HasHookImports() || !__s2sdk_GetEntityClassname || !__s2sdk_IsClientAlive ||
        !__s2sdk_IsClientInGame || !__s2sdk_GetMaxClients || !__s2sdk_GetClientPawn ||
        !__s2sdk_PlayerSlotToEntHandle || !__s2sdk_RemoveEntity || !EnsureEngine()) {
        return false;
    }
    if (!ResolveSchemaField("CBaseEntity", "m_iTeamNum", sizeof(std::uint8_t), g_team) ||
        !ResolveSchemaField("CBasePlayerPawn", "m_hController", sizeof(std::uint32_t), g_controller) ||
        !ResolveSchemaField("CBasePlayerPawn", "m_pItemServices", sizeof(void*), g_itemServices) ||
        !ResolveSchemaField("CCSPlayer_ItemServices", "m_bHasDefuser", sizeof(bool), g_hasDefuser)) {
        return false;
    }
    void* const touch = ProbeSignature(g_defuserTouch.signature);
    void* const give = ProbeSignature(SignatureKey{"FunRounds::GiveDefuser"});
    if (!touch || !give) return false;
    g_giveDefuser = reinterpret_cast<GiveDefuserFn>(give);
    return true;
}

bool SetC4DefuseAccess(bool enabled) {
    if (!enabled) {
        return StopDefuse();
    }
    if (g_defuseActive) {
        return true;
    }
#if defined(_WIN32)
    const plg::vector factoryArgs{Pointer, Pointer, Pointer, Pointer};
#else
    // SysV passes each Vector in an SSE eightbyte plus a float.
    const plg::vector factoryArgs{Pointer, Pointer, Double, Float, Double, Float};
#endif
    g_defuseGameThread = std::this_thread::get_id();
    if (HasC4DefuseAccessSupport() && g_factory.install(Pointer, factoryArgs) &&
        g_select.install(Bool, {Pointer, Pointer, Pointer}) && g_begin.install(Void, {Pointer, Pointer}) &&
        g_selectCompare.set(true) && g_beginCompare.set(true)) {
        try {
            EnsureMapEndRegistered();
        } catch (...) {
            (void)StopDefuse();
            return false;
        }
        g_defuseActive = true;
        return true;
    }
    (void)StopDefuse();
    return false;
}

bool SetC4PlantBlocked(bool blocked) {
    if (blocked) {
        if (!g_plantBlocked) {
            if (!HasC4PlantBlockSupport() || !g_plant.install(Void, {Pointer})) {
                (void)g_plant.remove();
                return false;
            }
            g_plantBlocked = true;
        }
        return true;
    }
    g_plantBlocked = false;
    return g_plant.remove();
}

bool SetDefuserPickupAccess(bool enabled, DefuserPickupCallback callback) {
    if (!enabled) {
        if (g_defuserOwner && g_defuserOwner != callback) return false;
        return StopDefuserPickup();
    }
    if (!callback || (g_defuserOwner && g_defuserOwner != callback)) return false;
    if (g_defuserPickupActive) {
        if (g_defuserGameThread != std::this_thread::get_id()) return false;
        g_defuserCallback = callback;
        return true;
    }
    if (!HasDefuserPickupAccessSupport()) return false;
    g_defuserGameThread = std::this_thread::get_id();
    if (!g_defuserTouch.install(UInt64, {Pointer, Pointer})) {
        (void)StopDefuserPickup();
        return false;
    }
    try {
        EnsureMapEndRegistered();
    } catch (...) {
        (void)StopDefuserPickup();
        return false;
    }
    g_defuserOwner = callback;
    g_defuserCallback = callback;
    g_defuserPickupActive = true;
    return true;
}

bool ShutdownC4Access() noexcept {
    try {
        const bool plant = SetC4PlantBlocked(false);
        const bool defuse = StopDefuse();
        const bool pickup = StopDefuserPickup();
        if (plant && defuse && pickup) {
            g_plantingTeams.clear();
            g_consumedDefusers.clear();
            g_giveDefuser = nullptr;
            g_selectCompare = {g_selectCompare.signature, g_selectCompare.widthKey};
            g_beginCompare = {g_beginCompare.signature, g_beginCompare.widthKey};
        }
        return plant && defuse && pickup;
    } catch (...) {
        return false;
    }
}

} // namespace funrounds::native::detail

extern "C" PLUGIN_API bool HasC4DefuseAccessSupport() {
    try { return funrounds::native::detail::HasC4DefuseAccessSupport(); } catch (...) { return false; }
}
extern "C" PLUGIN_API bool HasC4PlantBlockSupport() {
    try { return funrounds::native::detail::HasC4PlantBlockSupport(); } catch (...) { return false; }
}
extern "C" PLUGIN_API bool SetC4DefuseAccess(bool enabled) {
    try { return funrounds::native::detail::SetC4DefuseAccess(enabled); } catch (...) { return false; }
}
extern "C" PLUGIN_API bool SetC4PlantBlocked(bool blocked) {
    try { return funrounds::native::detail::SetC4PlantBlocked(blocked); } catch (...) { return false; }
}
extern "C" PLUGIN_API bool HasDefuserPickupAccessSupport() {
    try { return funrounds::native::detail::HasDefuserPickupAccessSupport(); } catch (...) { return false; }
}
extern "C" PLUGIN_API bool SetDefuserPickupAccess(bool enabled,
                                                   funrounds::native::detail::DefuserPickupCallback callback) {
    try { return funrounds::native::detail::SetDefuserPickupAccess(enabled, callback); } catch (...) { return false; }
}
