// Copyright (C) 2026 Mai Ooizumi
// SPDX-License-Identifier: AGPL-3.0-or-later

#include <cstddef>
#include <cstdlib>
#include <iostream>
#include <source_location>

#include "private_volume.cpp"

namespace plg {
decltype(Log) Log = [](std::string_view, Severity, const source_location&) {};
decltype(BeginZone) BeginZone = [](std::string_view, const source_location&) -> zone { return 0; };
decltype(EndZone) EndZone = nullptr;
} // namespace plg

namespace {

struct Recipient {
    CCheckTransmitInfo info;
    CBitVec<MAX_EDICTS> transmit;
    CBitVec<MAX_EDICTS> transmitAlways;
    CBitVec<MAX_EDICTS> transmitOutOfPVS;
    CBitVec<MAX_EDICTS> nonTransmit;

    explicit Recipient(int slot) {
        info.m_nPlayerSlot = CPlayerSlot(slot);
        info.m_pTransmitEntity = &transmit;
        info.m_pTransmitAlways = &transmitAlways;
        info.m_pTransmitOutOfPVS = &transmitOutOfPVS;
        info.m_pNonTransmitEntity = &nonTransmit;
        Reset();
    }

    Recipient(const Recipient&) = delete;
    Recipient& operator=(const Recipient&) = delete;

    void Reset() {
        transmit.SetAll();
        transmitAlways.SetAll();
        transmitOutOfPVS.SetAll();
        nonTransmit.ClearAll();
    }

    bool IsTransmitted(int entIndex) const { return transmit.IsBitSet(entIndex); }
    bool IsTransmitAlways(int entIndex) const { return transmitAlways.IsBitSet(entIndex); }
    bool IsTransmitOutOfPVS(int entIndex) const { return transmitOutOfPVS.IsBitSet(entIndex); }
    bool IsNonTransmit(int entIndex) const { return nonTransmit.IsBitSet(entIndex); }
};

struct Dispatch {
    void** recipients;
    int count;
    int reason;
};

constexpr int kVolumeEntIndex = 0x2001;
constexpr int kHandle = 0x72002001;
constexpr int kPawn = 0x41002003;
constexpr int kController = 0x12002006;
int g_pawn;
alignas(CEntityIdentity) std::byte g_volumeIdentityBuf[sizeof(CEntityIdentity)]{};
alignas(CEntityInstance) std::byte g_volumeBuf[sizeof(CEntityInstance)]{};
int g_world;

CEntityIdentity* VolumeIdentity() noexcept { return reinterpret_cast<CEntityIdentity*>(g_volumeIdentityBuf); }
CEntityInstance* VolumeEntity() noexcept { return reinterpret_cast<CEntityInstance*>(g_volumeBuf); }
int g_removeCalls;
int g_pawnController = kController;
bool g_valid = true;
bool g_rejectMapCallback = true;
bool g_master = true;
bool g_exposure = true;
bool g_inFlight = false;
polyhook::CallbackHandler g_transmit;
polyhook::CallbackHandler g_mapEnd;

void Require(bool result, std::source_location location = std::source_location::current()) {
    if (!result) {
        std::cerr << "private volume check failed at " << location.line() << '\n';
        std::exit(1);
    }
}

polyhook::CallbackHandler& Callback(polyhook::HookHandle hook) {
    return hook == &g_world ? g_mapEnd : g_transmit;
}

void Snapshot(Recipient& a, Recipient& b) {
    void* entries[] = {&a.info, &b.info};
    Dispatch dispatch{entries, 2, 0};
    if (g_transmit) {
        (void)g_transmit(VolumeEntity(), &dispatch, 0, nullptr, polyhook::CallbackType::Post);
    }
}

void Remove(std::int32_t handle) {
    Require(handle == kHandle && g_valid);
    ++g_removeCalls;
    Recipient a{2}, b{3};
    Snapshot(a, b); // Removal can run the sender synchronously.
    Require(!a.IsTransmitted(kVolumeEntIndex) && !a.IsTransmitAlways(kVolumeEntIndex) &&
            !a.IsTransmitOutOfPVS(kVolumeEntIndex) && a.IsNonTransmit(kVolumeEntIndex) &&
            !b.IsTransmitted(kVolumeEntIndex) && !b.IsTransmitAlways(kVolumeEntIndex) &&
            !b.IsTransmitOutOfPVS(kVolumeEntIndex) && b.IsNonTransmit(kVolumeEntIndex));
}

void Finish(void* network) {
    Require(network == &g_world);
    if (g_inFlight) {
        Require(g_transmit != nullptr);
        Recipient a{2}, b{3};
        Snapshot(a, b);
        Require(!a.IsTransmitted(kVolumeEntIndex) && !a.IsTransmitAlways(kVolumeEntIndex) &&
                !a.IsTransmitOutOfPVS(kVolumeEntIndex) && !b.IsTransmitted(kVolumeEntIndex) &&
                !b.IsTransmitAlways(kVolumeEntIndex) && !b.IsTransmitOutOfPVS(kVolumeEntIndex));
        g_inFlight = false;
    }
}

} // namespace

namespace funrounds::native::detail {
bool EnsureEngine() { return true; }
void* ProbeSignature(SignatureKey, std::source_location) noexcept { return reinterpret_cast<void*>(Finish); }

void* EntityFromHandle(std::int32_t handle) noexcept {
    if (handle == kPawn) return &g_pawn;
    return g_valid && handle == kHandle ? static_cast<void*>(VolumeEntity()) : nullptr;
}
std::int32_t HandleFromEntity(void* entity) noexcept {
    if (entity == &g_pawn) return kPawn;
    return g_valid && entity == static_cast<void*>(VolumeEntity()) ? kHandle : -1;
}
} // namespace funrounds::native::detail

int main() {
    VolumeIdentity()->m_EHandle = CEntityHandle(static_cast<std::uint32_t>(kHandle));
    VolumeEntity()->m_pEntity = VolumeIdentity();

    const auto post = polyhook::CallbackType::Post;
    __polyhook_FindVirtual2 = [](void* object, void*) { return object; };
    __polyhook_AddCallback = [](void* hook, polyhook::CallbackType, polyhook::CallbackHandler cb) {
        if (hook == &g_world && g_rejectMapCallback) return false;
        Callback(hook) = cb;
        return true;
    };
    __polyhook_RemoveCallback = [](void* hook, polyhook::CallbackType, polyhook::CallbackHandler) {
        Require(!g_inFlight);
        Callback(hook) = nullptr;
        return true;
    };
    __polyhook_IsCallbackRegistered = [](void* hook, polyhook::CallbackType, polyhook::CallbackHandler cb) {
        return Callback(hook) == cb;
    };
    __polyhook_GetArgumentPointer = [](void* param, std::uint64_t) -> void* { return static_cast<Dispatch*>(param)->recipients; };
    __polyhook_GetArgumentInt32 = [](void* param, std::uint64_t index) {
        const auto& p = *static_cast<Dispatch*>(param);
        return index == 1 ? p.reason : p.count;
    };
    __s2sdk_QueryInterface = [](const plg::string& module, const plg::string&) -> void* {
        return module == "engine2" ? static_cast<void*>(&g_world) : static_cast<void*>(VolumeEntity());
    };
    __s2sdk_GetSchemaOffset = [](const plg::string&, const plg::string&) { return 0; };
    __s2sdk_IsValidEntHandle = [](std::int32_t handle) { return g_valid && handle == kHandle; };
    __s2sdk_GetEntityClassname = [](std::int32_t handle) -> plg::string {
        return handle == kHandle ? "post_processing_volume" : "player";
    };
    __s2sdk_RemoveEntity = Remove;
    __s2sdk_IsClientInGame = [](std::int32_t slot) { return slot == 2 || slot == 3; };
    __s2sdk_PlayerSlotToEntHandle = [](std::int32_t slot) { return slot == 2 ? kController : -1; };
    __s2sdk_GetClientPawn = [](std::int32_t) -> void* { return &g_pawn; };
    __s2sdk_EntHandleToEntPointer = funrounds::native::detail::EntityFromHandle;
    __s2sdk_EntPointerToEntHandle = funrounds::native::detail::HandleFromEntity;
    __s2sdk_GetEntSchema2 = [](void*, const plg::string&, const plg::string& field, std::int32_t) -> std::int64_t {
        if (field == "m_pEntity") return reinterpret_cast<std::intptr_t>(VolumeIdentity());
        if (field == "m_bMaster") return g_master;
        return field == "m_bExposureControl" && g_exposure;
    };
    __s2sdk_SetEntSchema2 = [](void* entity, const plg::string& type, const plg::string& field,
                             std::int64_t value, bool network, std::int32_t) {
        Require(entity == static_cast<void*>(VolumeEntity()) && type == "CPostProcessingVolume" && network);
        if (field == "m_bMaster") g_master = value != 0;
        if (field == "m_bExposureControl") g_exposure = value != 0;
    };
    __s2sdk_GetEntSchemaEnt2 = [](void*, const plg::string&, const plg::string&, std::int32_t) { return g_pawnController; };

    Require(!SetPrivateVolumeRecipient(kHandle, -1, -1, -1));
    Require(!g_transmit && !g_mapEnd);
    g_rejectMapCallback = false;
    Require(SetPrivateVolumeRecipient(kHandle, -1, -1, -1));
    // Verify null/bounds guards on FilterTransmit and ClearOldWorld.
    Require(g_transmit(VolumeEntity(), nullptr, 0, nullptr, post) == polyhook::ResultType::Ignored);
    Require(g_mapEnd(&g_world, nullptr, 0, nullptr, post) == polyhook::ResultType::Ignored);
    {
        Dispatch nullRecipients{nullptr, 2, 0};
        Require(g_transmit(VolumeEntity(), &nullRecipients, 0, nullptr, post) == polyhook::ResultType::Ignored);
        Recipient safe{3};
        void* entries[] = {nullptr, &safe.info};
        Dispatch zeroCount{entries, 0, 0};
        Require(g_transmit(VolumeEntity(), &zeroCount, 0, nullptr, post) == polyhook::ResultType::Ignored);
        Require(safe.IsTransmitted(kVolumeEntIndex) && safe.IsTransmitAlways(kVolumeEntIndex));
        Dispatch mixedNull{entries, 2, 0};
        Require(g_transmit(VolumeEntity(), &mixedNull, 0, nullptr, post) == polyhook::ResultType::Ignored);
        Require(!safe.IsTransmitted(kVolumeEntIndex) && !safe.IsTransmitAlways(kVolumeEntIndex) &&
                !safe.IsTransmitOutOfPVS(kVolumeEntIndex) && safe.IsNonTransmit(kVolumeEntIndex));
    }

    Recipient owner{2}, other{3};
    Snapshot(owner, other);
    Require(!owner.IsTransmitted(kVolumeEntIndex) && !owner.IsTransmitAlways(kVolumeEntIndex) &&
            !owner.IsTransmitOutOfPVS(kVolumeEntIndex) && owner.IsNonTransmit(kVolumeEntIndex) &&
            !other.IsTransmitted(kVolumeEntIndex) && !other.IsTransmitAlways(kVolumeEntIndex) &&
            !other.IsTransmitOutOfPVS(kVolumeEntIndex) && other.IsNonTransmit(kVolumeEntIndex));

    Require(SetPrivateVolumeRecipient(kHandle, 2, kController, kPawn));
    owner.Reset();
    other.Reset();
    Snapshot(owner, other);
    Require(owner.IsTransmitted(kVolumeEntIndex) && owner.IsTransmitAlways(kVolumeEntIndex) &&
            owner.IsTransmitOutOfPVS(kVolumeEntIndex) && !owner.IsNonTransmit(kVolumeEntIndex) &&
            !other.IsTransmitted(kVolumeEntIndex) && !other.IsTransmitAlways(kVolumeEntIndex) &&
            !other.IsTransmitOutOfPVS(kVolumeEntIndex) && other.IsNonTransmit(kVolumeEntIndex));
    g_pawnController = kController + 1; // BOT takeover or replacement controller
    Snapshot(owner, other);
    Require(!owner.IsTransmitted(kVolumeEntIndex) && !owner.IsTransmitAlways(kVolumeEntIndex) &&
            !owner.IsTransmitOutOfPVS(kVolumeEntIndex) && owner.IsNonTransmit(kVolumeEntIndex));
    g_pawnController = kController;

    RetirePrivateVolume(kHandle);
    RetirePrivateVolume(kHandle);
    Require(g_removeCalls == 1);
    Require(!SetPrivateVolumeRecipient(kHandle, 2, kController, kPawn));
    // No update, repeated End or SDK round-table dependency before this snapshot.
    owner.Reset();
    other.Reset();
    Snapshot(owner, other);
    Require(!owner.IsTransmitted(kVolumeEntIndex) && !owner.IsTransmitAlways(kVolumeEntIndex) &&
            !owner.IsTransmitOutOfPVS(kVolumeEntIndex) && owner.IsNonTransmit(kVolumeEntIndex) &&
            !other.IsTransmitted(kVolumeEntIndex) && !other.IsTransmitAlways(kVolumeEntIndex) &&
            !other.IsTransmitOutOfPVS(kVolumeEntIndex) && other.IsNonTransmit(kVolumeEntIndex));

    g_valid = false;
    owner.Reset();
    other.Reset();
    Snapshot(owner, other);
    Require(owner.IsTransmitted(kVolumeEntIndex) && other.IsTransmitted(kVolumeEntIndex));
    g_valid = true;
    Require(SetPrivateVolumeRecipient(kHandle, -1, -1, -1));
    Dispatch worldEnd{nullptr, 0, NETWORK_DISCONNECT_LOOPDEACTIVATE};
    (void)g_mapEnd(&g_world, &worldEnd, 0, nullptr, post);
    RetirePrivateVolume(kHandle); // stale consumer handle must not delete in the new world
    Require(g_removeCalls == 1);
    Snapshot(owner, other);
    Require(owner.IsTransmitted(kVolumeEntIndex) && other.IsTransmitted(kVolumeEntIndex));

    Require(SetPrivateVolumeRecipient(kHandle, -1, -1, -1));
    RetirePrivateVolume(kHandle);
    g_inFlight = true;
    Require(funrounds::native::detail::ShutdownPrivateVolumes());
    Require(!g_transmit && !g_mapEnd && !g_inFlight);
    Require(g_valid && !g_master && !g_exposure && g_removeCalls == 2);
}
