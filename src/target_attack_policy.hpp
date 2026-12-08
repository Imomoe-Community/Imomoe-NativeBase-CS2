// Copyright (C) 2026 Mai Ooizumi
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <cstdint>

namespace funrounds::native::detail {

using BlockAttack = bool (*)(std::int32_t pawn);
using AttackInputFilter = std::uint64_t (*)(std::int32_t pawn, std::uint64_t rawButtons);
using CommandAssist = std::uint32_t (*)(std::int32_t pawnHandle,
                                        std::uint64_t rawButtons,
                                        std::uint64_t suppressedAttackMask,
                                        float& pitch,
                                        float& yaw,
                                        std::uint64_t& outInjectButtons,
                                        std::uint64_t& outClearButtons);

class AttackPolicies {
public:
    explicit operator bool() const noexcept { return block_ || filter_ || assist_; }

    template <typename Attach, typename Detach>
    bool SetBlock(BlockAttack next, Attach attach, Detach detach) {
        return Set(block_, next, attach, detach);
    }

    template <typename Attach, typename Detach>
    bool SetFilter(AttackInputFilter next, Attach attach, Detach detach) {
        return Set(filter_, next, attach, detach);
    }

    template <typename Attach, typename Detach>
    bool SetAssist(CommandAssist next, Attach attach, Detach detach) {
        return Set(assist_, next, attach, detach);
    }

    CommandAssist Assist() const noexcept { return assist_; }

    std::uint64_t SuppressionMask(std::int32_t pawn, std::uint64_t rawButtons,
                                  std::uint64_t attackBits) const {
        std::uint64_t mask = 0;
        if (block_ && block_(pawn)) mask |= attackBits;
        if (filter_) mask |= filter_(pawn, rawButtons) & attackBits;
        return mask;
    }

private:
    template <typename Callback, typename Attach, typename Detach>
    bool Set(Callback& current, Callback next, Attach attach, Detach detach) {
        if (next) {
            if (current) return current == next;
            if (!*this && !attach()) return false;
            current = next;
            return true;
        }
        current = nullptr;
        return *this || detach();
    }

    BlockAttack block_{};
    AttackInputFilter filter_{};
    CommandAssist assist_{};
};

// CInButtonState encodes active, changed, and scroll in words 0, 1, and 2.
// Every scroll state contains a press; the changed word alone can be a release.
// Explicit subtick presses count even when the command ends with the button up.
template <typename Command>
std::uint64_t RawAttackButtons(const Command& cmd, std::uint64_t attackBits) {
    const auto& live = cmd.m_ButtonStates.m_pButtonStates;
    std::uint64_t raw = live[0] | (live[2] & attackBits);
    if (cmd.has_base()) {
        const auto& base = cmd.base();
        if (base.has_buttons_pb()) {
            const auto& buttons = base.buttons_pb();
            raw |= (buttons.buttonstate1() | buttons.buttonstate3()) & attackBits;
        }
        for (const auto& step : base.subtick_moves()) {
            if (step.pressed()) raw |= step.button() & attackBits;
        }
    }
    return raw;
}

template <typename Command>
void StripAttackButtons(Command& cmd, std::uint64_t mask, std::uint64_t primary,
                        std::uint64_t secondary) {
    for (auto& state : cmd.m_ButtonStates.m_pButtonStates) state &= ~mask;
    if (cmd.has_base()) {
        auto* base = cmd.mutable_base();
        if (base->has_buttons_pb()) {
            auto* buttons = base->mutable_buttons_pb();
            buttons->set_buttonstate1(buttons->buttonstate1() & ~mask);
            buttons->set_buttonstate2(buttons->buttonstate2() & ~mask);
            buttons->set_buttonstate3(buttons->buttonstate3() & ~mask);
        }
        for (auto& step : *base->mutable_subtick_moves()) {
            if ((step.button() & mask) == 0) continue;
            if (const auto keep = step.button() & ~mask) step.set_button(keep);
            else step.clear_button();
        }
    }
    if (mask & primary) cmd.set_attack1_start_history_index(-1);
    if (mask & secondary) cmd.set_attack2_start_history_index(-1);
}

} // namespace funrounds::native::detail
