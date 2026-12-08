// Copyright (C) 2026 Mai Ooizumi
// SPDX-License-Identifier: AGPL-3.0-or-later

#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <source_location>

#include "silhouette_glow_policy.hpp"

namespace {

void require(bool condition, const std::source_location& location = std::source_location::current()) {
    if (!condition) {
        std::cerr << "silhouette glow policy check failed at line " << location.line() << '\n';
        std::abort();
    }
}

} // namespace

int main() {
    using namespace funrounds::native::silhouette_glow;

    require(ValidateGlowConfig(GlowConfig{false, 0, -1, -1, -1, -99}));
    require(ValidateGlowConfig(GlowConfig{true, 0xFF112233u, 3, 5000, 0, -1}));
    require(ValidateGlowConfig(GlowConfig{true, 0xFF112233u, 3, 0, 0, 2}));
    require(!ValidateGlowConfig(GlowConfig{true, 0, 4, 5000, 0, -1}));
    require(!ValidateGlowConfig(GlowConfig{true, 0, -1, 5000, 0, -1}));
    require(!ValidateGlowConfig(GlowConfig{true, 0, 3, -1, 0, -1}));
    require(!ValidateGlowConfig(GlowConfig{true, 0, 3, 500, 600, -1}));
    require(!ValidateGlowConfig(GlowConfig{true, 0, 3, 500, 0, -2}));

    const ViewerTransmitRule rule{0x1234, (std::uint64_t{1} << 0) | (std::uint64_t{1} << 63), std::uint64_t{1} << 63, false};
    require(EvaluateViewerTransmit(rule, -1) == TransmitDecision::Deny);
    require(EvaluateViewerTransmit(rule, 64) == TransmitDecision::Deny);
    require(EvaluateViewerTransmit(rule, 1) == TransmitDecision::Deny);
    require(EvaluateViewerTransmit(rule, 0) == TransmitDecision::AllowDefaultPvs);
    require(EvaluateViewerTransmit(rule, 63) == TransmitDecision::AllowForceCrossPvs);

    ViewerTransmitRule retiredRule = rule;
    retiredRule.retired = true;
    require(EvaluateViewerTransmit(retiredRule, 0) == TransmitDecision::Deny);
    require(EvaluateViewerTransmit(retiredRule, 63) == TransmitDecision::Deny);

    ViewerTransmitTable table;
    require(table.Empty());

    const std::int32_t handles1[]{10, -1, 20, 10};
    const std::uint64_t viewers1[]{0b0011u, 0b1111u, 0b0100u, 0b1001u};
    const std::uint64_t pvs1[]{0b0001u, 0u, 0b0100u, 0b1000u};
    require(table.Replace(handles1, viewers1, pvs1, 4));
    require(table.Rules().size() == 2);
    require(table.Rules()[0].entity == 10);
    require(table.Rules()[0].viewerMask == 0b1001u);
    require(table.Rules()[0].forcePvsMask == 0b1000u);
    require(table.Rules()[1].entity == 20);
    require(table.Rules()[1].viewerMask == 0b0100u);

    table.Retire(10);
    table.Retire(30);
    table.Retire(-1);
    require(table.Rules().size() == 3);
    require(EvaluateViewerTransmit(table.Rules()[0], 0) == TransmitDecision::Deny);
    require(EvaluateViewerTransmit(table.Rules()[0], 3) == TransmitDecision::Deny);

    // Replacing must preserve retired entities until OnEntityDeleted removes them.
    const std::int32_t handles2[]{10, 40};
    const std::uint64_t viewers2[]{0xFFFFu, 0b0010u};
    const std::uint64_t pvs2[]{0xFFFFu, 0u};
    require(table.Replace(handles2, viewers2, pvs2, 2));
    require(table.Rules().size() == 3); // 10 (retired), 30 (retired), 40 (active)
    require(table.Rules()[0].retired);
    require(table.Rules()[1].retired);
    require(table.Rules()[2].entity == 40 && !table.Rules()[2].retired);

    require(table.EraseDeleted(10));
    require(!table.EraseDeleted(10));
    require(table.Rules().size() == 2);

    table.ClearAll();
    require(table.Empty());

    const std::uint16_t activeIndices[]{5, 12, 439};
    require(IsActiveNetworkableIndex(activeIndices, 3, 5));
    require(IsActiveNetworkableIndex(activeIndices, 3, 439));
    require(!IsActiveNetworkableIndex(activeIndices, 3, 440));
    require(!IsActiveNetworkableIndex(activeIndices, 3, -1));
    require(!IsActiveNetworkableIndex(activeIndices, 3, kMaxTransmitEdicts));
    require(!IsActiveNetworkableIndex(nullptr, 0, 5));

    require(CanForceCrossPvsEntity(false, activeIndices, 3, 439));
    require(CanForceCrossPvsEntity(true, nullptr, 0, 440));
    require(!CanForceCrossPvsEntity(false, activeIndices, 3, 440));
    require(!CanForceCrossPvsEntity(true, activeIndices, 3, -1));
    require(!CanForceCrossPvsEntity(true, activeIndices, 3, kMaxTransmitEdicts));
    return 0;
}
