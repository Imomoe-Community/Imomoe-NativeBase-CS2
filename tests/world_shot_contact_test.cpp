// Copyright (C) 2026 Mai Ooizumi
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "movement_trace.cpp"

#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <limits>
#include <type_traits>

namespace plg {
decltype(Log) Log = [](std::string_view, Severity, const source_location&) {};
decltype(BeginZone) BeginZone = [](std::string_view, const source_location&) -> zone { return 0; };
decltype(EndZone) EndZone = nullptr;
} // namespace plg

namespace {

bool g_allowEngine = true;
int g_fakeVtableSentinel = 0;
void* g_fakeVtable = &g_fakeVtableSentinel;
void* g_fakeReceiver = &g_fakeVtable;
std::int32_t g_shooterHandle = static_cast<std::int32_t>(0x80010002U);
std::int32_t g_worldHandle = 0;

alignas(CEntityIdentity) std::byte g_shooterIdentityBuf[sizeof(CEntityIdentity)]{};
alignas(CEntityInstance) std::byte g_shooterBuf[sizeof(CEntityInstance)]{};
alignas(CEntityIdentity) std::byte g_hitIdentityBuf[sizeof(CEntityIdentity)]{};
alignas(CEntityInstance) std::byte g_hitBuf[sizeof(CEntityInstance)]{};

using SurfaceProps = std::remove_const_t<std::remove_pointer_t<decltype(CGameTrace::m_pSurfaceProperties)>>;
SurfaceProps g_surfaceProps{};

struct TraceScript {
    bool didHit{};
    bool startInSolid{};
    bool setEnt{true};
    bool setSurface{true};
    float fraction{0.5f};
    Vector endPos{100.0f, 0.0f, 64.0f};
    Vector normal{-1.0f, 0.0f, 0.0f};
    std::uint32_t entryIndex{};
    std::uint32_t surfaceHash{0xA1B2C3D4U};
};

TraceScript g_script{};
int g_traceCalls{};

void Check(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "world_shot_contact_test failed: " << message << '\n';
        std::exit(1);
    }
}

bool FakeTraceShape(void* receiver, const Ray_t&, const Vector& start, const Vector&, CTraceFilter*, CGameTrace* outTrace) {
    Check(receiver == g_fakeReceiver, "unexpected trace receiver");
    ++g_traceCalls;
    outTrace->Init();
    outTrace->m_vStartPos = start;
    outTrace->m_flFraction = g_script.didHit ? g_script.fraction : 1.0f;
    outTrace->m_bStartInSolid = g_script.startInSolid;
    outTrace->m_vEndPos = g_script.endPos;
    outTrace->m_vHitNormal = g_script.normal;
    if (g_script.setEnt) {
        auto* identity = reinterpret_cast<CEntityIdentity*>(g_hitIdentityBuf);
        auto* instance = reinterpret_cast<CEntityInstance*>(g_hitBuf);
        std::memset(g_hitIdentityBuf, 0, sizeof(g_hitIdentityBuf));
        std::memset(g_hitBuf, 0, sizeof(g_hitBuf));
        identity->m_EHandle.Init(static_cast<int>(g_script.entryIndex), 1);
        instance->m_pEntity = identity;
        outTrace->m_pEnt = instance;
    }
    if (g_script.setSurface) {
        g_surfaceProps = {};
        g_surfaceProps.m_nameHash = g_script.surfaceHash;
        outTrace->m_pSurfaceProperties = &g_surfaceProps;
    }
    return g_script.didHit;
}

void SeedEnvironment() {
    std::memset(g_shooterIdentityBuf, 0, sizeof(g_shooterIdentityBuf));
    std::memset(g_shooterBuf, 0, sizeof(g_shooterBuf));
    auto* shooterIdentity = reinterpret_cast<CEntityIdentity*>(g_shooterIdentityBuf);
    auto* shooter = reinterpret_cast<CEntityInstance*>(g_shooterBuf);
    shooterIdentity->m_EHandle.Init(2, 0x4000);
    shooter->m_pEntity = shooterIdentity;

    g_allowEngine = true;
    g_fakeReceiver = &g_fakeVtable;
    g_worldHandle = 0;
    g_traceCalls = 0;
    g_script = {};
    funrounds::native::detail::g_queryAddresses = {FakeTraceShape, &g_fakeReceiver, g_fakeReceiver};
    __s2sdk_EntHandleToEntPointer = [](std::int32_t handle) -> void* {
        if (handle == g_shooterHandle) {
            return g_shooterBuf;
        }
        if (handle == g_worldHandle) {
            return g_hitBuf;
        }
        return nullptr;
    };
    __s2sdk_EntPointerToEntHandle = [](void* entity) -> std::int32_t {
        if (entity == g_shooterBuf) {
            return g_shooterHandle;
        }
        if (entity == g_hitBuf) {
            return g_worldHandle;
        }
        return -1;
    };
}

} // namespace

namespace funrounds::native::detail {
bool EnsureEngine() { return g_allowEngine; }
void* ProbeSignature(SignatureKey, std::source_location) noexcept { return nullptr; }
int ProbeOffset(OffsetKey, std::source_location) noexcept { return -1; }
void InvalidGamedata(std::string_view, std::source_location) noexcept {}
bool ResolveSchemaField(const char*, const char*, std::size_t, SchemaField&, std::source_location) noexcept { return false; }
void* EntityFromHandle(std::int32_t handle) noexcept {
    return __s2sdk_EntHandleToEntPointer ? __s2sdk_EntHandleToEntPointer(handle) : nullptr;
}
std::int32_t HandleFromEntity(void* entity) noexcept {
    return __s2sdk_EntPointerToEntHandle ? __s2sdk_EntPointerToEntHandle(entity) : -1;
}
bool IsPlayerPawn(std::int32_t) noexcept { return true; }
} // namespace funrounds::native::detail

int main() {
    SeedEnvironment();
    Check(HasWorldShotContactSupport(), "support should be true with engine, bridges, and query");

    g_allowEngine = false;
    Check(!HasWorldShotContactSupport(), "support must be false without engine");
    g_allowEngine = true;
    __s2sdk_EntHandleToEntPointer = nullptr;
    Check(!HasWorldShotContactSupport(), "support must be false without handle bridge");
    SeedEnvironment();

    const Vector muzzle{0.0f, 0.0f, 64.0f};
    const Vector impact{100.0f, 0.0f, 64.0f};
    bool outHit = true;
    Vector outEndPos{};
    Vector outNormal{};
    std::uint32_t outSurface = 99U;
    std::int32_t outEntity = 77;

    // Invalid inputs return false with deterministic miss outputs without tracing.
    Check(!TraceWorldShotContact(-1, muzzle, impact, outHit, outEndPos, outNormal, outSurface, outEntity), "shooter -1 must fail");
    Check(!outHit && outEntity == -1 && outSurface == 0U && outNormal.LengthSqr() == 0.0f, "miss outputs on invalid shooter");
    Check(!TraceWorldShotContact(g_shooterHandle, muzzle, muzzle, outHit, outEndPos, outNormal, outSurface, outEntity), "zero distance must fail");
    const Vector nanVec{std::numeric_limits<float>::quiet_NaN(), 0.0f, 64.0f};
    Check(!TraceWorldShotContact(g_shooterHandle, nanVec, impact, outHit, outEndPos, outNormal, outSurface, outEntity), "NaN muzzle must fail");
    Check(g_traceCalls == 0, "invalid inputs must not invoke trace");

    // Valid world brush hit accepts signed negative shooter handle and populates all outputs.
    g_script.didHit = true;
    g_script.entryIndex = 0;
    g_script.endPos = {100.2f, 0.0f, 64.0f};
    g_script.normal = {-1.0f, 0.0f, 0.0f};
    g_script.surfaceHash = 0xDEADBEEFU;
    Check(TraceWorldShotContact(g_shooterHandle, muzzle, impact, outHit, outEndPos, outNormal, outSurface, outEntity), "world hit query should succeed");
    Check(outHit && outEntity == 0 && outSurface == 0xDEADBEEFU, "world hit outputs mismatch");
    Check(std::abs(outEndPos.x - 100.0f) < 1e-4f && std::abs(outNormal.x + 1.0f) < 1e-4f, "world hit vectors mismatch");

    // Valid negative signed world handle is accepted (must not check > 0).
    g_worldHandle = static_cast<std::int32_t>(0xF0000000U);
    Check(TraceWorldShotContact(g_shooterHandle, muzzle, impact, outHit, outEndPos, outNormal, outSurface, outEntity), "negative valid entity handle should succeed");
    Check(outHit && outEntity == g_worldHandle, "negative valid entity handle must round-trip");
    g_worldHandle = 0;

    // Non-world prop hit returns true with outHit=false and deterministic miss outputs.
    g_script.entryIndex = 5;
    Check(TraceWorldShotContact(g_shooterHandle, muzzle, impact, outHit, outEndPos, outNormal, outSurface, outEntity), "non-world hit should return true");
    Check(!outHit && outEntity == -1 && outSurface == 0U && outNormal.LengthSqr() == 0.0f, "non-world hit must report miss");

    // StartInSolid, missing surface, zero normal, or distant endPos all return true with outHit=false.
    g_script.entryIndex = 0;
    g_script.startInSolid = true;
    Check(TraceWorldShotContact(g_shooterHandle, muzzle, impact, outHit, outEndPos, outNormal, outSurface, outEntity) && !outHit, "startInSolid must miss");
    g_script.startInSolid = false;
    g_script.setSurface = false;
    Check(TraceWorldShotContact(g_shooterHandle, muzzle, impact, outHit, outEndPos, outNormal, outSurface, outEntity) && !outHit, "missing surface must miss");
    g_script.setSurface = true;
    g_script.normal = {0.0f, 0.0f, 0.0f};
    Check(TraceWorldShotContact(g_shooterHandle, muzzle, impact, outHit, outEndPos, outNormal, outSurface, outEntity) && !outHit, "zero normal must miss");
    g_script.normal = {-1.0f, 0.0f, 0.0f};
    g_script.endPos = {101.0f, 0.0f, 64.0f};
    Check(TraceWorldShotContact(g_shooterHandle, muzzle, impact, outHit, outEndPos, outNormal, outSurface, outEntity) && !outHit, "distant contact must miss");

    // Non-finite trace output returns false with deterministic miss outputs.
    g_script.endPos = {std::numeric_limits<float>::infinity(), 0.0f, 64.0f};
    Check(!TraceWorldShotContact(g_shooterHandle, muzzle, impact, outHit, outEndPos, outNormal, outSurface, outEntity) && !outHit, "infinite endPos must fail");
    g_script.endPos = {100.0f, 0.0f, 64.0f};

    // Unresolvable world handle returns false.
    g_worldHandle = -1;
    Check(!TraceWorldShotContact(g_shooterHandle, muzzle, impact, outHit, outEndPos, outNormal, outSurface, outEntity) && !outHit, "invalid handle from entity must fail");

    return 0;
}
