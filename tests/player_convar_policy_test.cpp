// Copyright (C) 2026 Mai Ooizumi
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "player_convar_policy.hpp"

#include <array>
#include <cstdint>
#include <cstring>
#include <limits>

namespace {

using namespace funrounds::native::detail;

struct MockConVarSlot {
    std::uint64_t handle{};
    void* data{};
};

} // namespace

int main() {
    static_assert(kConVarValueOffset == 0x58);
    static_assert(kConVarBoolViewSize == 0x59);
    static_assert(kConVarFloatViewSize == 0x5C);
    static_assert(kDisableAutoBunnyhopBit == (1u << 7));
    static_assert(kAllMovementConVarBits == 0xFFu);
    static_assert(!NormalizeTriStateBool(-1).has_value());
    static_assert(NormalizeTriStateBool(0) == false);
    static_assert(NormalizeTriStateBool(1) == true);
    static_assert(NormalizeTriStateBool(42) == true);

    if (!ValidNonNegativeFloat(0.0F) || !ValidNonNegativeFloat(5.2F)) return 1;
    if (ValidNonNegativeFloat(-0.001F) || ValidNonNegativeFloat(std::numeric_limits<float>::quiet_NaN()) ||
        ValidNonNegativeFloat(std::numeric_limits<float>::infinity())) {
        return 2;
    }

    struct Harness {
        MockConVarSlot slot{0x1234ULL, reinterpret_cast<void*>(0xDEADBEEFULL)};
        std::array<std::uint8_t, 7> movInsn{};
        std::array<std::uint8_t, 7> leaInsn{};
    } h;

    // MOV RAX, [RIP + disp32] pointing directly to &h.slot.data (ConVarData**).
    const auto dataAddr = reinterpret_cast<std::intptr_t>(&h.slot.data);
    const auto movNext = reinterpret_cast<std::intptr_t>(h.movInsn.data() + 7);
    const auto movDisp = static_cast<std::int32_t>(dataAddr - movNext);
    h.movInsn[0] = 0x48;
    h.movInsn[1] = 0x8B;
    h.movInsn[2] = 0x05;
    std::memcpy(h.movInsn.data() + 3, &movDisp, sizeof(movDisp));
    if (DecodeConVarRefAddress(h.movInsn.data()) != &h.slot.data) return 3;

    // LEA RCX, [RIP + disp32] pointing to &h.slot (CConVarBase), resolving +sizeof(void*).
    const auto baseAddr = reinterpret_cast<std::intptr_t>(&h.slot);
    const auto leaNext = reinterpret_cast<std::intptr_t>(h.leaInsn.data() + 7);
    const auto leaDisp = static_cast<std::int32_t>(baseAddr - leaNext);
    h.leaInsn[0] = 0x4C;
    h.leaInsn[1] = 0x8D;
    h.leaInsn[2] = 0x0D;
    std::memcpy(h.leaInsn.data() + 3, &leaDisp, sizeof(leaDisp));
    if (DecodeConVarRefAddress(h.leaInsn.data()) != &h.slot.data) return 4;

    // Reject non-RIP-relative encodings or unrelated opcodes.
    std::array<std::uint8_t, 7> invalidRex{0x40, 0x8B, 0x05, 0, 0, 0, 0};
    std::array<std::uint8_t, 7> invalidOp{0x48, 0x89, 0x05, 0, 0, 0, 0};
    std::array<std::uint8_t, 7> invalidModRm{0x48, 0x8B, 0x00, 0, 0, 0, 0};
    if (DecodeConVarRefAddress(nullptr) != nullptr ||
        DecodeConVarRefAddress(invalidRex.data()) != nullptr ||
        DecodeConVarRefAddress(invalidOp.data()) != nullptr ||
        DecodeConVarRefAddress(invalidModRm.data()) != nullptr) {
        return 5;
    }

    return 0;
}
