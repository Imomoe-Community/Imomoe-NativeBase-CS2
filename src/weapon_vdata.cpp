// Copyright (C) 2026 Mai Ooizumi
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "weapon_vdata.hpp"

#include <cstring>
#include <thread>

#include <plugin_export.h>
#include <polyhook/polyhook.hpp>

#include "detour_slot.hpp"
#include "engine.hpp"
#include "firearm_types.hpp"

namespace funrounds::native::detail {
namespace {

using Callback = std::uint32_t (*)(std::int32_t, std::int32_t, std::int32_t, std::int32_t,
                                   std::int32_t&, std::int32_t&, float&, float&, float&, float&, float&);
using Phase = polyhook::CallbackType;
using Result = polyhook::ResultType;
constexpr auto kWeaponGunFire = SignatureKey{"FunRounds::WeaponGunFire"};
constexpr auto kWeaponShotgunFire = SignatureKey{"FunRounds::WeaponShotgunFire"};

template <typename T>
struct VDataField {
    const char* name;
    std::uint32_t bit;
    T WeaponVDataSnapshot::*member;
    SchemaField schema{};

    bool resolve() { return ResolveSchemaField("CCSWeaponBaseVData", name, sizeof(T), schema); }
};

struct Metadata {
    void* gunFire{};
    void* shotgunFire{};
    SchemaField controller{}, weaponType{};
    FirearmTypes firearms;
    std::uint32_t taserType{};
    VDataField<std::int32_t> integers[2]{
        {"m_nNumBullets", kWeaponVDataNumBulletsBit, &WeaponVDataSnapshot::numBullets},
        {"m_nDamage", kWeaponVDataDamageBit, &WeaponVDataSnapshot::damage},
    };
    VDataField<float> floats[5]{
        {"m_flHeadshotMultiplier", kWeaponVDataHeadshotMultiplierBit, &WeaponVDataSnapshot::headshotMultiplier},
        {"m_flArmorRatio", kWeaponVDataArmorRatioBit, &WeaponVDataSnapshot::armorRatio},
        {"m_flPenetration", kWeaponVDataPenetrationBit, &WeaponVDataSnapshot::penetration},
        {"m_flRange", kWeaponVDataRangeBit, &WeaponVDataSnapshot::range},
        {"m_flRangeModifier", kWeaponVDataRangeModifierBit, &WeaponVDataSnapshot::rangeModifier},
    };

    template <typename Visit>
    void forEachField(Visit visit) {
        for (auto& field : integers) visit(field);
        for (auto& field : floats) visit(field);
    }
} g_metadata;

struct Hook {
    void* entry{};
    polyhook::HookHandle handle{};
    bool attempted{};
    DetourSlot slot() { return {entry, handle, &attempted}; }
};

struct State {
    Hook gun{}, shotgun{};
    Callback owner{}, callback{};
    std::thread::id gameThread{};
} g_state;

thread_local WeaponVDataFrame g_frame;

bool Resolve() {
    if (g_metadata.gunFire) return true;
    if (!EnsureEngine() || !__s2sdk_GetMaxClients || !__s2sdk_IsClientInGame || !__s2sdk_PlayerSlotToEntHandle ||
        !__s2sdk_GetClientPawn || !__s2sdk_GetClientActiveWeapon || !__s2sdk_GetEntityOwner || !__s2sdk_GetWeaponVData ||
        !__polyhook_HookDetour || !__polyhook_FindDetour || !__polyhook_UnhookDetour || !__polyhook_AddCallback ||
        !__polyhook_RemoveCallback || !__polyhook_IsCallbackRegistered || !__polyhook_AreCallbacksRegistered ||
        !__polyhook_GetArgumentPointer) return false;
    Metadata next{};
    next.gunFire = ProbeSignature(kWeaponGunFire);
    next.shotgunFire = ProbeSignature(kWeaponShotgunFire);
    if (!next.gunFire || !next.shotgunFire ||
        !ResolveSchemaField("CBasePlayerPawn", "m_hController", sizeof(std::uint32_t), next.controller) ||
        !ResolveSchemaField("CCSWeaponBaseVData", "m_WeaponType", sizeof(std::uint32_t), next.weaponType) ||
        !next.firearms.resolve() || !ResolveWeaponType("WEAPONTYPE_TASER", next.taserType)) return false;
    bool fieldsReady = true;
    next.forEachField([&](auto& field) { if (!field.resolve()) fieldsReady = false; });
    if (!fieldsReady) return false;
    g_metadata = next;
    return true;
}

void WriteFields(void* vdata, std::uint32_t mask, const WeaponVDataSnapshot& values) noexcept {
    g_metadata.forEachField([&](const auto& field) {
        if (mask & field.bit) {
            const auto& value = values.*field.member;
            std::memcpy(static_cast<std::byte*>(vdata) + field.schema.offset, &value, sizeof(value));
        }
    });
}

void BeginShot(polyhook::ParametersHandle params) {
    auto* weapon = polyhook::GetArgument<void*>(params, 0);
    const auto weaponHandle = HandleFromEntity(weapon);
    if (!weapon || EntityFromHandle(weaponHandle) != weapon) return;
    const auto owner = s2sdk::GetEntityOwner(weaponHandle);
    auto* pawn = static_cast<std::byte*>(EntityFromHandle(owner));
    std::int32_t slot{}, pawnHandle{}, controllerHandle{};
    if (!ResolvePlayerIdentity(pawn, g_metadata.controller, slot, pawnHandle, controllerHandle) ||
        pawnHandle != owner || s2sdk::GetClientActiveWeapon(slot) != weaponHandle) return;
    auto* vdata = static_cast<std::byte*>(s2sdk::GetWeaponVData(weaponHandle));
    if (!vdata) return;
    std::uint32_t type{};
    std::memcpy(&type, vdata + g_metadata.weaponType.offset, sizeof(type));
    if (!g_metadata.firearms.contains(type) && type != g_metadata.taserType) return;

    WeaponVDataSnapshot original;
    g_metadata.forEachField([&](const auto& field) {
        auto& value = original.*field.member;
        std::memcpy(&value, vdata + field.schema.offset, sizeof(value));
    });
    auto candidate = original;
    const auto requested = g_state.callback(slot, pawnHandle, controllerHandle, weaponHandle, candidate.numBullets,
        candidate.damage, candidate.headshotMultiplier, candidate.armorRatio, candidate.penetration,
        candidate.range, candidate.rangeModifier);
    WeaponVDataSnapshot sanitized;
    auto mask = SanitizeWeaponVDataOverride(requested, candidate, sanitized);
    g_metadata.forEachField([&](const auto& field) {
        if (sanitized.*field.member == original.*field.member) mask &= ~field.bit;
    });
    g_frame.apply(vdata, mask, original, sanitized, WriteFields);
}

Result FireScope(polyhook::HookHandle, polyhook::ParametersHandle params, std::int32_t,
                 polyhook::ReturnHandle, Phase phase) noexcept {
    if (std::this_thread::get_id() != g_state.gameThread) return Result::Ignored;
    if (phase == Phase::Post) {
        g_frame.leave(WriteFields);
    } else {
        g_frame.enter(WriteFields, [&] { if (params && g_state.callback) BeginShot(params); });
    }
    return Result::Ignored;
}

bool Attach(Callback callback) {
    if (!callback || (g_state.owner && g_state.owner != callback)) return false;
    if (g_state.owner && g_state.gameThread != std::this_thread::get_id()) return false;
    if (g_state.callback) return true;
    if (!Resolve()) return false;
    g_state.owner = callback;
    g_state.gameThread = std::this_thread::get_id();
    using T = polyhook::DataType;
    auto gun = g_state.gun.slot();
    auto shotgun = g_state.shotgun.slot();
    try {
        if (gun.Acquire(g_metadata.gunFire, [] {
                return polyhook::HookDetour(g_metadata.gunFire, T::Bool, {T::Pointer, T::Float, T::UInt32, T::UInt32},
                                            -1, kWeaponGunFire.name().data());
            }) && shotgun.Acquire(g_metadata.shotgunFire, [] {
                return polyhook::HookDetour(g_metadata.shotgunFire, T::Int64, {T::Pointer, T::Float},
                                            -1, kWeaponShotgunFire.name().data());
            }) && gun.Add(Phase::Post, FireScope) && shotgun.Add(Phase::Post, FireScope) &&
            gun.Add(Phase::Pre, FireScope) && shotgun.Add(Phase::Pre, FireScope)) {
            g_state.callback = callback;
            return true;
        }
    } catch (...) {
        // A partially registered pair follows the same rollback path.
    }
    (void)ShutdownWeaponVDataOverride();
    return false;
}

} // namespace

bool ShutdownWeaponVDataOverride() noexcept {
    try {
        if ((g_state.owner && g_state.gameThread != std::this_thread::get_id()) || g_frame.busy()) return false;
        g_state.callback = nullptr;
        const auto remove = [](DetourSlot slot) {
            return slot.Remove(Phase::Pre, FireScope) && slot.Remove(Phase::Post, FireScope) && slot.Release();
        };
        const bool shotgunClean = remove(g_state.shotgun.slot());
        if (!remove(g_state.gun.slot()) || !shotgunClean) return false;
        g_state.owner = nullptr;
        return true;
    } catch (...) {
        return false;
    }
}

void ResetWeaponVDataOverrideMetadata() noexcept { g_metadata = {}; }

} // namespace funrounds::native::detail

extern "C" PLUGIN_API bool HasWeaponVDataOverrideSupport() noexcept {
    try {
        return funrounds::native::detail::Resolve();
    } catch (...) {
        return false;
    }
}

extern "C" PLUGIN_API bool SetWeaponVDataOverrideCallback(bool enabled, funrounds::native::detail::Callback callback) noexcept {
    try {
        using namespace funrounds::native::detail;
        return enabled ? Attach(callback) : (g_state.owner && g_state.owner != callback) || ShutdownWeaponVDataOverride();
    } catch (...) {
        return false;
    }
}
