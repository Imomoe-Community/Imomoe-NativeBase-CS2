// Copyright (C) 2026 Mai Ooizumi
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace funrounds::native::silhouette_glow {

inline constexpr std::int32_t kMaxTransmitEdicts = 16384;

constexpr bool IsActiveNetworkableIndex(const std::uint16_t* indices, std::size_t count,
                                        std::int32_t entityIndex) noexcept {
    if (entityIndex < 0 || entityIndex >= kMaxTransmitEdicts || !indices || count == 0) {
        return false;
    }
    const auto target = static_cast<std::uint16_t>(entityIndex);
    for (std::size_t i = 0; i < count; ++i) {
        if (indices[i] == target) {
            return true;
        }
    }
    return false;
}

constexpr bool CanForceCrossPvsEntity(bool unionAlreadySet, const std::uint16_t* indices,
                                      std::size_t count, std::int32_t entityIndex) noexcept {
    if (entityIndex < 0 || entityIndex >= kMaxTransmitEdicts) {
        return false;
    }
    return unionAlreadySet || IsActiveNetworkableIndex(indices, count, entityIndex);
}

struct GlowConfig {
    bool enabled{};
    std::uint32_t rgba{};
    std::int32_t glowType{};
    std::int32_t range{};
    std::int32_t rangeMin{};
    std::int32_t team{-1};
};

constexpr bool ValidateGlowConfig(const GlowConfig& c) noexcept {
    if (!c.enabled) {
        return true;
    }
    return c.glowType >= 0 && c.glowType <= 3 && c.range >= 0 && c.rangeMin >= 0 &&
           (c.range == 0 || c.rangeMin <= c.range) && c.team >= -1;
}

struct ViewerTransmitRule {
    std::int32_t entity{-1};
    std::uint64_t viewerMask{};
    std::uint64_t forcePvsMask{};
    bool retired{};
};

enum class TransmitDecision {
    Deny,
    AllowDefaultPvs,
    AllowForceCrossPvs,
};

constexpr TransmitDecision EvaluateViewerTransmit(const ViewerTransmitRule& rule, std::int32_t slot) noexcept {
    if (rule.retired || slot < 0 || slot >= 64) {
        return TransmitDecision::Deny;
    }
    const std::uint64_t bit = std::uint64_t{1} << static_cast<unsigned>(slot);
    if ((rule.viewerMask & bit) == 0) {
        return TransmitDecision::Deny;
    }
    return (rule.forcePvsMask & bit) != 0 ? TransmitDecision::AllowForceCrossPvs : TransmitDecision::AllowDefaultPvs;
}

class ViewerTransmitTable {
public:
    bool Replace(const std::int32_t* handles, const std::uint64_t* viewerMasks,
                 const std::uint64_t* forcePvsMasks, std::size_t count) {
        if (count > 0 && (!handles || !viewerMasks || !forcePvsMasks)) {
            return false;
        }
        std::vector<ViewerTransmitRule> next;
        next.reserve(rules_.size() + count);
        for (const auto& existing : rules_) {
            if (existing.retired) {
                next.push_back(existing);
            }
        }
        for (std::size_t i = 0; i < count; ++i) {
            const auto entity = handles[i];
            if (entity == -1) {
                continue;
            }
            const auto existing = std::ranges::find(next, entity, &ViewerTransmitRule::entity);
            if (existing != next.end()) {
                if (existing->retired) {
                    continue;
                }
                existing->viewerMask = viewerMasks[i];
                existing->forcePvsMask = forcePvsMasks[i];
            } else {
                next.push_back({entity, viewerMasks[i], forcePvsMasks[i], false});
            }
        }
        rules_ = std::move(next);
        return true;
    }

    void Retire(std::int32_t entity) {
        if (entity == -1) {
            return;
        }
        const auto existing = std::ranges::find(rules_, entity, &ViewerTransmitRule::entity);
        if (existing != rules_.end()) {
            existing->viewerMask = 0;
            existing->forcePvsMask = 0;
            existing->retired = true;
        } else {
            rules_.push_back({entity, 0, 0, true});
        }
    }

    bool EraseDeleted(std::int32_t entity) {
        return std::erase_if(rules_, [entity](const ViewerTransmitRule& rule) { return rule.entity == entity; }) > 0;
    }

    void ClearAll() noexcept {
        rules_.clear();
    }

    bool Empty() const noexcept {
        return rules_.empty();
    }

    const std::vector<ViewerTransmitRule>& Rules() const noexcept {
        return rules_;
    }

private:
    std::vector<ViewerTransmitRule> rules_;
};

} // namespace funrounds::native::silhouette_glow
