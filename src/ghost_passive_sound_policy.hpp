// Copyright (C) 2026 Mai Ooizumi
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

#include "ghost_passive_sound_catalog.hpp"
#include "ghost_radar_policy.hpp"

namespace funrounds::native::ghost_passive_sound {

// Out-of-table WeaponSound_t sentinel for CMsgTEFireBullets.sound_type.
// Client FX_FireBullets looks up sound_type in CCSWeaponBaseVData::m_aShootSounds
// (CUtlOrderedMap) and skips gunfire audio while preserving tracers and impacts
// when the key is absent (also avoids sound_type == 2 which maps to 18).
inline constexpr std::int32_t kSilentFireBulletsSoundType = 255;

struct DeafListener {
    std::int32_t pawnHandle{-1};
    std::int32_t slot{-1};
    std::int32_t userId{ghost_radar::kInvalidUserId};
};

inline bool IsDeafRecipient(std::int32_t recipientSlot,
                            std::int32_t liveUserId,
                            std::span<const DeafListener> listeners) noexcept {
    if (recipientSlot < 0 || static_cast<std::size_t>(recipientSlot) >= ghost_radar::kMaxClientSlots ||
        liveUserId == ghost_radar::kInvalidUserId) {
        return false;
    }
    return std::any_of(listeners.begin(), listeners.end(), [=](const DeafListener& listener) {
        return listener.slot == recipientSlot && listener.userId == liveUserId;
    });
}

inline constexpr bool IsGunfireSoundEventName(std::string_view name) noexcept {
    constexpr std::string_view kWeaponPrefix = "Weapon_";
    if (!name.starts_with(kWeaponPrefix)) {
        return false;
    }
    const auto dot = name.find('.', kWeaponPrefix.size());
    if (dot == std::string_view::npos) {
        return false;
    }
    const auto weapon = name.substr(kWeaponPrefix.size(), dot - kWeaponPrefix.size());
    if (weapon.empty() || weapon == "C4" || weapon == "Knife" || weapon == "Bayonet" ||
        weapon == "HEGrenade" || weapon == "Flashbang" || weapon == "SmokeGrenade" ||
        weapon == "Molotov" || weapon == "IncGrenade" || weapon == "Decoy") {
        return false;
    }
    const auto suffix = name.substr(dot + 1);
    return suffix.starts_with("Single") || suffix.starts_with("Silenced") ||
           suffix.starts_with("Burst") || suffix == "Shot" || suffix == "Primary" ||
           suffix == "Fire";
}

inline bool ShouldFilterStartSoundEvent(std::int32_t sourceEntityIndex,
                                        std::uint32_t soundEventHash,
                                        std::int32_t recipientSlot,
                                        std::span<const std::uint32_t> passiveSoundEventHashes,
                                        const std::vector<ghost_radar::Target>& ghostTargets,
                                        const std::vector<std::uint32_t>& hiddenFullHandles) noexcept {
    if (sourceEntityIndex < 0 || recipientSlot < 0 ||
        static_cast<std::size_t>(recipientSlot) >= ghost_radar::kMaxClientSlots ||
        !IsKnownPassiveSoundEvent(soundEventHash, passiveSoundEventHashes)) {
        return false;
    }

    const auto target = std::lower_bound(ghostTargets.begin(), ghostTargets.end(), sourceEntityIndex,
                                         [](const ghost_radar::Target& candidate, std::int32_t index) {
                                             return candidate.entityIndex < index;
                                         });
    if (target == ghostTargets.end() || target->entityIndex != sourceEntityIndex ||
        (target->enemyRecipients & (UINT64_C(1) << static_cast<unsigned int>(recipientSlot))) == 0) {
        return false;
    }

    return std::binary_search(hiddenFullHandles.begin(), hiddenFullHandles.end(), target->fullHandle);
}

} // namespace funrounds::native::ghost_passive_sound
