// Copyright (C) 2026 Mai Ooizumi
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <initializer_list>
#include <limits>

namespace funrounds::native::detail {

inline constexpr std::uint32_t kAssistApplyAngles = 1u << 0;
inline constexpr std::uint32_t kAssistMovementFix = 1u << 1;
inline constexpr std::uint32_t kAssistApplyButtons = 1u << 2;
inline constexpr std::uint32_t kAssistPitchOnly = 1u << 3;
inline constexpr std::uint64_t kAssistDuckBit = 1ULL << 2;
inline constexpr std::uint64_t kAssistPrimaryBit = 1ULL << 0;
inline constexpr std::uint64_t kAssistSecondaryBit = 1ULL << 11;
inline constexpr std::uint64_t kAssistAllowedButtons = kAssistPrimaryBit | kAssistDuckBit | kAssistSecondaryBit;
inline constexpr std::int32_t kGeFireBulletsMessageId = 452;

template <typename BaseCommand>
std::array<float, 2> ReadAssistAngles(const BaseCommand& base) {
    if (base.has_viewangles()) {
        const auto& angles = base.viewangles();
        return {angles.x(), angles.y()};
    }
    // Button-only commands still reach the callback; only their aim is absent.
    constexpr float missing = std::numeric_limits<float>::quiet_NaN();
    return {missing, missing};
}

constexpr bool IsSynthesizedPrimaryAttack(std::uint64_t rawButtons,
                                            std::uint64_t suppressedMask,
                                            std::uint32_t assistFlags,
                                            std::uint64_t injectButtons,
                                            std::uint64_t clearButtons) noexcept {
    return (rawButtons & kAssistPrimaryBit) == 0 &&
           (suppressedMask & kAssistPrimaryBit) == 0 &&
           (assistFlags & kAssistApplyButtons) != 0 &&
           (injectButtons & kAssistPrimaryBit) != 0 &&
           (clearButtons & kAssistPrimaryBit) == 0;
}

inline void RestoreFireBulletsRecipient(std::int32_t shooterSlot,
                                        std::int32_t& clientCount,
                                        std::uint64_t& clientMask) noexcept {
    if (shooterSlot < 0 || shooterSlot >= 64) {
        return;
    }
    clientMask |= (std::uint64_t{1} << static_cast<unsigned>(shooterSlot));
    if (clientCount >= 0 && clientCount <= shooterSlot) {
        clientCount = shooterSlot + 1;
    }
}

class SynthesizedAttackScopeStack {
public:
    static constexpr int kCapacity = 8;

    void Push(std::int32_t slot) noexcept {
        if (depth_ < kCapacity) {
            slots_[static_cast<std::size_t>(depth_)] = slot;
        }
        ++depth_;
    }

    void Pop() noexcept {
        if (depth_ > 0) {
            --depth_;
        }
    }

    void SetTop(std::int32_t slot) noexcept {
        if (depth_ > 0 && depth_ <= kCapacity) {
            slots_[static_cast<std::size_t>(depth_ - 1)] = slot;
        }
    }

    std::int32_t ActiveSlot() const noexcept {
        if (depth_ <= 0 || depth_ > kCapacity) {
            return -1;
        }
        return slots_[static_cast<std::size_t>(depth_ - 1)];
    }

    bool Empty() const noexcept { return depth_ == 0; }

private:
    std::array<std::int32_t, kCapacity> slots_{};
    int depth_{0};
};

inline float NormalizeYaw(float deg) noexcept {
    if (!std::isfinite(deg)) return 0.0f;
    float wrapped = std::fmod(deg, 360.0f);
    if (wrapped <= -180.0f) wrapped += 360.0f;
    if (wrapped > 180.0f) wrapped -= 360.0f;
    return wrapped == -0.0f ? 0.0f : wrapped;
}

inline float ClampPitch(float deg) noexcept {
    if (!std::isfinite(deg)) return 0.0f;
    return std::clamp(deg, -89.0f, 89.0f);
}

inline void RotateMoveForYawDelta(float forward,
                                  float left,
                                  float oldYawDeg,
                                  float newYawDeg,
                                  float& outForward,
                                  float& outLeft) noexcept {
    if (!std::isfinite(forward) || !std::isfinite(left) || !std::isfinite(oldYawDeg) || !std::isfinite(newYawDeg)) {
        outForward = 0.0f;
        outLeft = 0.0f;
        return;
    }
    if (forward == 0.0f && left == 0.0f) {
        outForward = 0.0f;
        outLeft = 0.0f;
        return;
    }
    constexpr float kPi = 3.14159265358979323846f;
    const float deltaRad = (oldYawDeg - newYawDeg) * (kPi / 180.0f);
    const float c = std::cos(deltaRad);
    const float s = std::sin(deltaRad);
    float nf = forward * c - left * s;
    float nl = forward * s + left * c;
    const float limit = std::max({1.0f, std::fabs(forward), std::fabs(left)});
    const float maxAxis = std::max(std::fabs(nf), std::fabs(nl));
    if (maxAxis > limit) {
        const float scale = limit / maxAxis;
        nf *= scale;
        nl *= scale;
    }
    outForward = nf;
    outLeft = nl;
}

template <typename Command>
void ApplyAssistButtons(Command& cmd,
                        std::uint64_t injectBits,
                        std::uint64_t clearBits,
                        std::uint64_t suppressedAttackMask,
                        std::uint64_t primaryBit,
                        std::uint64_t secondaryBit) {
    injectBits &= kAssistAllowedButtons & ~suppressedAttackMask;
    clearBits = (clearBits & kAssistAllowedButtons) & ~injectBits;

    if (clearBits != 0) {
        for (auto& state : cmd.m_ButtonStates.m_pButtonStates) state &= ~clearBits;
        if (cmd.has_base()) {
            auto* base = cmd.mutable_base();
            if (base->has_buttons_pb()) {
                auto* buttons = base->mutable_buttons_pb();
                buttons->set_buttonstate1(buttons->buttonstate1() & ~clearBits);
                buttons->set_buttonstate2(buttons->buttonstate2() & ~clearBits);
                buttons->set_buttonstate3(buttons->buttonstate3() & ~clearBits);
            }
            for (auto& step : *base->mutable_subtick_moves()) {
                if ((step.button() & clearBits) == 0) continue;
                if (const auto keep = step.button() & ~clearBits) step.set_button(keep);
                else step.clear_button();
            }
        }
        if (clearBits & primaryBit) cmd.set_attack1_start_history_index(-1);
        if (clearBits & secondaryBit) cmd.set_attack2_start_history_index(-1);
    }

    if (injectBits != 0) {
        cmd.m_ButtonStates.m_pButtonStates[0] |= injectBits;
        cmd.m_ButtonStates.m_pButtonStates[1] &= ~injectBits;
        if (cmd.has_base()) {
            auto* base = cmd.mutable_base();
            auto* buttons = base->mutable_buttons_pb();
            buttons->set_buttonstate1(buttons->buttonstate1() | injectBits);
            buttons->set_buttonstate2(buttons->buttonstate2() & ~injectBits);
            for (auto& step : *base->mutable_subtick_moves()) {
                if (step.pressed() || (step.button() & injectBits) == 0) continue;
                if (const auto keep = step.button() & ~injectBits) step.set_button(keep);
                else step.clear_button();
            }
        }
        const int historySize = cmd.input_history_size();
        if (historySize > 0) {
            if ((injectBits & primaryBit) != 0 && cmd.attack1_start_history_index() < 0) {
                cmd.set_attack1_start_history_index(historySize - 1);
            }
            if ((injectBits & secondaryBit) != 0 && cmd.attack2_start_history_index() < 0) {
                cmd.set_attack2_start_history_index(historySize - 1);
            }
        }
    }
}

template <typename Command>
void ApplyAssistAngles(Command& cmd, float pitch, float yaw, bool applyMovementFix, bool pitchOnly = false) {
    if (!cmd.has_base() || !std::isfinite(pitch) || (!pitchOnly && !std::isfinite(yaw))) return;
    const float clampedPitch = ClampPitch(pitch);
    const float normYaw = pitchOnly ? 0.0f : NormalizeYaw(yaw);
    const auto setAngles = [&](auto* angles) {
        angles->set_x(clampedPitch);
        if (!pitchOnly) {
            angles->set_y(normYaw);
            angles->set_z(0.0f);
        }
    };
    auto* base = cmd.mutable_base();
    const bool hadBaseAngles = base->has_viewangles();
    const float oldYaw = hadBaseAngles ? base->viewangles().y() : normYaw;
    setAngles(base->mutable_viewangles());

    if (!pitchOnly && applyMovementFix && std::isfinite(oldYaw)) {
        const float fwd = base->forwardmove();
        const float left = base->leftmove();
        if (fwd != 0.0f || left != 0.0f) {
            float nf = fwd;
            float nl = left;
            RotateMoveForYawDelta(fwd, left, oldYaw, normYaw, nf, nl);
            base->set_forwardmove(nf);
            base->set_leftmove(nl);
        }
        for (auto& step : *base->mutable_subtick_moves()) {
            if (!step.has_analog_forward_delta() && !step.has_analog_left_delta()) continue;
            float nf = step.analog_forward_delta();
            float nl = step.analog_left_delta();
            RotateMoveForYawDelta(nf, nl, oldYaw, normYaw, nf, nl);
            step.set_analog_forward_delta(nf);
            step.set_analog_left_delta(nl);
        }
    }

    for (auto& step : *base->mutable_subtick_moves()) {
        step.clear_pitch_delta();
        if (!pitchOnly) step.clear_yaw_delta();
    }

    const int historyCount = cmd.input_history_size();
    const int attack1Idx = cmd.attack1_start_history_index();
    const int attack2Idx = cmd.attack2_start_history_index();
    for (int i = 0; i < historyCount; ++i) {
        auto* historyEntry = cmd.mutable_input_history(i);
        const bool hadAngles = historyEntry->has_view_angles();
        if (hadAngles || i == attack1Idx || i == attack2Idx || i + 1 == historyCount) {
            auto* angles = historyEntry->mutable_view_angles();
            if (pitchOnly && !hadAngles && hadBaseAngles) {
                angles->set_y(base->viewangles().y());
                angles->set_z(base->viewangles().z());
            }
            setAngles(angles);
        }
    }
}

} // namespace funrounds::native::detail
