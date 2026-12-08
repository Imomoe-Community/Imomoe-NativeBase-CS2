// Copyright (C) 2026 Mai Ooizumi
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "assist_trace.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>

#include <bspflags.h>
#include <const.h>
#include <entity2/entityinstance.h>
#include <gametrace.h>
#include <mathlib/vector.h>
#include <plugin_export.h>
#include <s2sdk/s2sdk.hpp>

#include "engine.hpp"

namespace funrounds::native::detail {
namespace {

using NavTraceFn = bool (*)(void*, const Vector&, const Vector&, const CBaseEntity*, uint64, uint8, uint8, CGameTrace*);
using GetSmokeDensityInLineFn = float (*)(const Vector*, const Vector*, Vector*);

struct AssistTraceState {
    void** navVtable{};
    NavTraceFn traceLine{};
    GetSmokeDensityInLineFn smokeDensity{};
};

AssistTraceState g_assistTrace;

bool FiniteVec(const plg::vec3& v) noexcept {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

bool EnsureEyeTraceReady() noexcept {
    if (g_assistTrace.navVtable && g_assistTrace.traceLine) return true;
    if (!EnsureEngine() || !__s2sdk_GetGameConfigVTable || !__s2sdk_GetGameConfigOffset) return false;
    auto* table = static_cast<void**>(ProbeVTable(VTableKey{"CNavPhysicsInterface"}));
    const auto slot = ProbeOffset(OffsetKey{"CNavPhysicsInterface::TraceLineIgnoreEntity"});
    if (!table || slot < 0 || slot >= 4096 || !table[slot]) return false;
    g_assistTrace.navVtable = table;
    g_assistTrace.traceLine = reinterpret_cast<NavTraceFn>(table[slot]);
    return true;
}

bool EnsureSmokeLosReady() noexcept {
    if (g_assistTrace.smokeDensity) return true;
    if (!EnsureEngine() || !__s2sdk_GetGameConfigSignature) return false;
    auto* fn = ProbeSignature(SignatureKey{"FunRounds::GetSmokeDensityInLine"});
    if (!fn) return false;
    g_assistTrace.smokeDensity = reinterpret_cast<GetSmokeDensityInLineFn>(fn);
    return true;
}

} // namespace

void ResetAssistTraceMetadata() noexcept {
    g_assistTrace = {};
}

} // namespace funrounds::native::detail

extern "C" PLUGIN_API bool HasEyeTargetTraceSupport() noexcept {
    try {
        return funrounds::native::detail::EnsureEyeTraceReady();
    } catch (...) {
        return false;
    }
}

extern "C" PLUGIN_API bool TraceEyeTarget(std::int32_t ignorePawnHandle,
                                          const plg::vec3& start,
                                          const plg::vec3& end,
                                          std::int32_t& outHitHandle,
                                          std::int32_t& outHitGroup,
                                          float& outFraction) noexcept {
    outHitHandle = -1;
    outHitGroup = -1;
    outFraction = 1.0f;

    try {
        using namespace funrounds::native::detail;
        if (!EnsureEyeTraceReady() || !FiniteVec(start) || !FiniteVec(end)) return false;
        const Vector startVec{start.x, start.y, start.z};
        const Vector endVec{end.x, end.y, end.z};
        if ((endVec - startVec).LengthSqr() <= 0.0f) return false;

        void* ignore = nullptr;
        if (ignorePawnHandle != -1) {
            ignore = EntityFromHandle(ignorePawnHandle);
            if (!ignore || HandleFromEntity(ignore) != ignorePawnHandle) return false;
        }

        CGameTrace trace;
        g_assistTrace.traceLine(&g_assistTrace.navVtable,
                                startVec,
                                endVec,
                                reinterpret_cast<const CBaseEntity*>(ignore),
                                MASK_SHOT,
                                COLLISION_GROUP_DEFAULT,
                                RNQUERY_OBJECTS_ALL,
                                &trace);
        if (trace.m_bStartInSolid || !std::isfinite(trace.m_flFraction)) return false;

        outFraction = std::clamp(trace.m_flFraction, 0.0f, 1.0f);
        outHitHandle = trace.m_pEnt ? HandleFromEntity(trace.m_pEnt) : -1;
        outHitGroup = trace.m_pHitbox ? static_cast<std::int32_t>(trace.m_pHitbox->m_nGroupId) : -1;
        return true;
    } catch (...) {
        outHitHandle = -1;
        outHitGroup = -1;
        outFraction = 1.0f;
        return false;
    }
}

extern "C" PLUGIN_API bool HasSmokeLineOfSightSupport() noexcept {
    try {
        return funrounds::native::detail::EnsureSmokeLosReady();
    } catch (...) {
        return false;
    }
}

extern "C" PLUGIN_API bool IsLineBlockedBySmoke(const plg::vec3& from, const plg::vec3& to) noexcept {
    try {
        using namespace funrounds::native::detail;
        // Fail-closed: if inputs are invalid or the native smoke query is unavailable, treat as blocked.
        if (!FiniteVec(from) || !FiniteVec(to) || !EnsureSmokeLosReady()) return true;
        const Vector fromVec{from.x, from.y, from.z};
        const Vector toVec{to.x, to.y, to.z};
        const float density = g_assistTrace.smokeDensity(&fromVec, &toVec, nullptr);
        return !std::isfinite(density) || density >= 1.0f;
    } catch (...) {
        return true;
    }
}
