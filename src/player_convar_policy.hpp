// Copyright (C) 2026 Mai Ooizumi
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>

namespace funrounds::native::detail {

inline constexpr std::size_t kConVarValueOffset = 0x58;
inline constexpr std::size_t kConVarBoolViewSize = kConVarValueOffset + sizeof(bool);
inline constexpr std::size_t kConVarFloatViewSize = kConVarValueOffset + sizeof(float);

enum PlayerMovementConVarBit : std::uint32_t {
    kEnableBunnyhoppingBit = 1u << 0,
    kAccelUseWeaponSpeedBit = 1u << 1,
    kStaminaMaxBit = 1u << 2,
    kStaminaJumpCostBit = 1u << 3,
    kStaminaLandCostBit = 1u << 4,
    kAccelerateBit = 1u << 5,
    kFrictionBit = 1u << 6,
    kDisableAutoBunnyhopBit = 1u << 7,
    kAllMovementConVarBits = (1u << 8) - 1u,
};

inline constexpr std::optional<bool> NormalizeTriStateBool(std::int32_t decision) noexcept {
    if (decision < 0) return std::nullopt;
    return decision != 0;
}

inline bool ValidNonNegativeFloat(float value) noexcept {
    return std::isfinite(value) && value >= 0.0F;
}

// Resolves the ConVarData** slot from a 7-byte RIP-relative MOV (0x8B -> *ref)
// or LEA (0x8D -> &CConVarBase, where m_pConVarData sits at +sizeof(void*)).
inline void* DecodeConVarRefAddress(const void* instruction) noexcept {
    if (!instruction) return nullptr;
    const auto* bytes = static_cast<const std::byte*>(instruction);
    const auto rex = std::to_integer<std::uint8_t>(bytes[0]);
    const auto opcode = std::to_integer<std::uint8_t>(bytes[1]);
    const auto modrm = std::to_integer<std::uint8_t>(bytes[2]);
    if ((rex != 0x48 && rex != 0x4C) || (opcode != 0x8B && opcode != 0x8D) || (modrm & 0xC7u) != 0x05u) {
        return nullptr;
    }
    std::int32_t disp{};
    std::memcpy(&disp, bytes + 3, sizeof(disp));
    const auto target = reinterpret_cast<std::intptr_t>(bytes + 7) + disp;
    const auto slotOffset = opcode == 0x8D ? static_cast<std::intptr_t>(sizeof(void*)) : 0;
    return reinterpret_cast<void*>(target + slotOffset);
}

} // namespace funrounds::native::detail
