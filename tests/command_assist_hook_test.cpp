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
bool rejectUnhook{};
int eventLookups{};
Callback rejectAdd{};

struct FakeFireBulletsSerializer {
    alignas(INetworkSerializerPB) std::byte storage[sizeof(INetworkSerializerPB)]{};
    const char* name{"CMsgTEFireBullets [452]"};
    std::int32_t id{452};

    INetworkSerializerPB* Get() noexcept {
        static_assert(sizeof(CUtlString) == sizeof(const char*));
        std::memset(storage, 0, sizeof(storage));
        std::memcpy(storage + offsetof(NetMessageInfo_t, m_szName), &name, sizeof(name));
        std::memcpy(storage + offsetof(NetMessageInfo_t, m_MessageId), &id, sizeof(id));
        return reinterpret_cast<INetworkSerializerPB*>(storage);
    }
} fakeFireBulletsSerializer;

struct FakeNetworkMessages final : INetworkMessages {
    bool allowFireBullets{true};
    void RegisterNetworkCategory(NetworkCategoryId, const char*) override {}
    void AssociateNetMessageWithChannelCategoryAbstract(INetworkSerializerPB*, NetworkCategoryId, bool) override {}
    bool SerializeAbstract(bf_write&, const CNetMessage*) override { return false; }
    bool UnserializeMessageInternal(bf_read&, CNetMessage*, int, CUtlString*) override { return false; }
    bool SerializeMessageInternal(bf_write&, const CNetMessage*) override { return false; }
    CNetMessage* UnserializeFromStream(bf_read&, int, CUtlString&) override { return nullptr; }
    void* RegisterNetworkFieldSerializer(const char*, NetworkSerializationMode_t, NetworkableDataType_t, int,
                                         NetworkFieldSerializeCB, NetworkFieldUnserializeCB, NetworkFieldInfoCB,
                                         NetworkFieldMetaInfoCB, NetworkableDataCB, NetworkFieldSerializerNameCB,
                                         NetworkFieldSerializeCB, NetworkFieldUnserializeCB) override {
        return nullptr;
    }
    void* RegisterNetworkArrayFieldSerializer(const char*, NetworkSerializationMode_t,
                                              NetworkFieldSerializeBufferCB, NetworkFieldUnserializeBufferCB,
                                              NetworkFieldInfoCB, NetworkFieldMetaInfoCB,
                                              NetworkFieldSerializeBufferCB, NetworkFieldUnserializeBufferCB) override {
        return nullptr;
    }
    NetMessageInfo_t* GetNetMessageInfo(INetworkSerializerPB* msg) override { return msg; }
    INetworkSerializerPB* FindNetworkMessage(const char*) override { return nullptr; }
    INetworkSerializerPB* FindNetworkMessagePartial(const char* partial) override {
        if (allowFireBullets && partial && std::string_view(partial) == "CMsgTEFireBullets [") {
            return fakeFireBulletsSerializer.Get();
        }
        return nullptr;
    }
    NetworkGroupId FindNetworkGroup(const char*, bool) override { return 0; }
    int GetNetworkGroupCount() override { return 0; }
    const char* GetNetworkGroupName(NetworkGroupId) override { return ""; }
    Color GetNetworkGroupColor(NetworkGroupId) override { return Color{}; }
    void AssociateNetMessageGroupIdWithChannelCategory(NetworkCategoryId, const char*) override {}
    void SetNetworkSerializationContextData(const char*, NetworkSerializationMode_t, NetworkContextData_t*) override {}
    NetworkContextDataId FindNetworkSerializationContextDataId(const char*) override { return 0; }
    NetworkContextData_t* GetNetworkSerializationContextData(NetworkContextDataId, NetworkSerializationMode_t) override { return nullptr; }
    void SetNetworkChangeTagCallback(const CUtlAbstractDelegate&) override {}
    INetworkSerializerPB* FindOrCreateNetMessage(NetworkMessageId, NetMessageAllocateFn_t, int, NetChannelBufType_t, bool, bool) override {
        return nullptr;
    }
    void RegisterNetworkFieldChangeCallbackInternal(const char*, uint64, NetworkFieldChangedDelegateType_t,
                                                    CUtlAbstractDelegate, NetworkFieldChangeCallbackPerformType_t, int) override {}
    void AllowAdditionalMessageRegistration(bool) override {}
    bool IsAdditionalMessageRegistrationAllowed() override { return false; }
    int GetFieldChangeCallbackOrderCount() override { return 0; }
    void GetFieldChangeCallbackPriorities(int, int*) override {}
    void RegisterFieldChangeCallbackPriority(int) override {}
    INetworkSerializerPB* FindNetworkMessageById(NetworkMessageId) override { return nullptr; }
    void SetIsForServer(bool) override {}
    bool GetIsForServer() override { return true; }
    void RegisterSchemaTypeOverride(const char*, const char*) override {}
    int ComputeOrderForPriority(int) override { return 0; }
    LoggingChannelID_t GetLoggingChannel() override { return 0; }
    void SetCoordEncodingParams(const void*) override {}
    const void* GetCoordEncodingParams() override { return nullptr; }
    ~FakeNetworkMessages() override = default;
} fakeNetworkMessages;
} // namespace

INetworkMessages::~INetworkMessages() = default;

namespace {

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
    __polyhook_UnhookDetour = [](void*) {
        if (rejectUnhook) return false;
        commandDetoured = false;
        return true;
    };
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
    __s2sdk_QueryInterface = [](const plg::string& module, const plg::string& iface) -> void* {
        if (module == "networksystem" && iface == NETWORKMESSAGES_INTERFACE_VERSION) {
            return &fakeNetworkMessages;
        }
        return &postEvent;
    };

    fakeNetworkMessages.allowFireBullets = false;
    Check(!HasCommandAssistSupport() && !SetCommandAssistCallback(true, First),
          "command assist should fail closed when CMsgTEFireBullets cannot be resolved");
    fakeNetworkMessages.allowFireBullets = true;
    Check(HasCommandAssistSupport(), "command assist support failed after restoring CMsgTEFireBullets");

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

    rejectAdd = nullptr;
    // Simulate >8 mid-command detach/reattach cycles (e.g. bullet kill triggers round_end before Post runs).
    for (int i = 0; i < native::SynthesizedAttackScopeStack::kCapacity + 4; ++i) {
        Check(SetCommandAssistCallback(true, First), "re-register assist before mid-command cycle");
        (void)native::FilterAttack(nullptr, nullptr, 0, nullptr, Phase::Pre);
        Check(!native::g_synthesizedAttackScope.Empty(), "FilterAttack pushed synthesized scope");
        Check(SetCommandAssistCallback(false, First), "mid-command assist detach failed");
        Check(commandDetoured, "mid-command assist detach must defer unhooking while RunCommand is active");
        Check(!native::ShutdownCommandAssist(), "ShutdownCommandAssist must refuse to unhook active RunCommand");
        Check(native::g_synthesizedAttackScope.Empty(), "mid-command assist detach leaked synthesized scope depth");
        (void)native::FinishAssistCommandScope(nullptr, nullptr, 0, nullptr, Phase::Post);
        (void)native::FinishAttackFilterScope(nullptr, nullptr, 0, nullptr, Phase::Post);
        if (i % 2 == 0) {
            native::FlushDeferredTargetAttackDetaches();
            Check(!commandDetoured && postEvent.callbacks.empty(),
                  "deferred flush did not detach assist hooks after RunCommand returned");
        }
    }
    native::FlushDeferredTargetAttackDetaches();
    Check(!commandDetoured && postEvent.callbacks.empty(),
          "deferred flush after mid-command cycles did not detach hooks");
    Check(SetCommandAssistCallback(true, First), "re-register assist after repeated mid-command detaches");
    (void)native::FilterAttack(nullptr, nullptr, 0, nullptr, Phase::Pre);
    native::g_synthesizedAttackScope.SetTop(4);
    Check(native::g_synthesizedAttackScope.ActiveSlot() == 4,
          "synthesized fire audio slot remained functional after >8 mid-command detaches");
    (void)native::FinishAssistCommandScope(nullptr, nullptr, 0, nullptr, Phase::Post);
    (void)native::FinishAttackFilterScope(nullptr, nullptr, 0, nullptr, Phase::Post);
    Check(native::g_synthesizedAttackScope.Empty(), "Post popped synthesized scope cleanly");
    Check(SetCommandAssistCallback(false, First) && !commandDetoured && postEvent.callbacks.empty(),
          "final assist cleanup failed");

    // Transient Release() failure on deferred flush must remain queued for retry on the next tick.
    Check(SetCommandAssistCallback(true, First), "re-register assist for transient release test");
    (void)native::FilterAttack(nullptr, nullptr, 0, nullptr, Phase::Pre);
    Check(SetCommandAssistCallback(false, First) && commandDetoured,
          "mid-command detach should defer before transient release test");
    (void)native::FinishAssistCommandScope(nullptr, nullptr, 0, nullptr, Phase::Post);
    (void)native::FinishAttackFilterScope(nullptr, nullptr, 0, nullptr, Phase::Post);
    rejectUnhook = true;
    native::FlushDeferredTargetAttackDetaches();
    Check(commandDetoured && !native::g_assistPostAttached && native::g_assistAudioDetachPending,
          "transient Release() failure must keep assist detach pending for retry");
    rejectUnhook = false;
    native::FlushDeferredTargetAttackDetaches();
    Check(!commandDetoured && !native::g_assistAudioDetachPending && postEvent.callbacks.empty(),
          "retry flush did not release command detour after transient failure");

    // Failed re-attach while a deferred command Post detach is pending must keep the detach queued.
    Check(SetCommandAssistCallback(true, First), "re-register assist for rollback pending test");
    (void)native::FilterAttack(nullptr, nullptr, 0, nullptr, Phase::Pre);
    Check(SetCommandAssistCallback(false, First) && native::g_assistPostAttached && native::g_assistAudioDetachPending,
          "mid-command detach did not leave command Post pending");
    // Remove FilterAttack first via flush? No: keep command active so hadCommandPost is true on re-attach failure.
    // Force SetAssist to fail after AttachAssistAudioHooks clears g_assistAudioDetachPending.
    Check(__polyhook_RemoveCallback(&runCommand, Phase::Pre, native::FilterAttack),
          "test setup could not clear FilterAttack before re-attach failure");
    rejectAdd = native::FilterAttack;
    Check(!SetCommandAssistCallback(true, First), "re-attach should fail when FilterAttack registration is rejected");
    rejectAdd = nullptr;
    Check(native::g_assistPostAttached && native::g_assistAudioDetachPending,
          "failed re-attach rollback must restore pending detach for leftover command Post");
    (void)native::FinishAssistCommandScope(nullptr, nullptr, 0, nullptr, Phase::Post);
    (void)native::FinishAttackFilterScope(nullptr, nullptr, 0, nullptr, Phase::Post);
    native::FlushDeferredTargetAttackDetaches();
    Check(!commandDetoured && !native::g_assistPostAttached && !native::g_assistAudioDetachPending &&
          postEvent.callbacks.empty(), "rollback-queued detach did not complete on flush");
}
