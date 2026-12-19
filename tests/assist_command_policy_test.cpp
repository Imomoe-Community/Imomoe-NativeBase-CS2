// Copyright (C) 2026 Mai Ooizumi
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "assist_command_policy.hpp"
#include "target_attack_policy.hpp"

#include <array>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <vector>

namespace {

using namespace funrounds::native::detail;
constexpr std::uint64_t primary = kAssistPrimaryBit;
constexpr std::uint64_t secondary = kAssistSecondaryBit;
constexpr std::uint64_t duck = kAssistDuckBit;
constexpr std::uint64_t jump = 1ULL << 1;
constexpr std::uint64_t use = 1ULL << 5;

struct Angle {
    float vx{}, vy{}, vz{};
    float x() const { return vx; }
    float y() const { return vy; }
    float z() const { return vz; }
    void set_x(float v) { vx = v; }
    void set_y(float v) { vy = v; }
    void set_z(float v) { vz = v; }
};

struct HistoryEntry {
    bool hasAngles{true};
    Angle angles{};
    bool has_view_angles() const { return hasAngles; }
    Angle* mutable_view_angles() {
        hasAngles = true;
        return &angles;
    }
};

struct Buttons {
    std::array<std::uint64_t, 3> words{};
    std::uint64_t buttonstate1() const { return words[0]; }
    std::uint64_t buttonstate2() const { return words[1]; }
    std::uint64_t buttonstate3() const { return words[2]; }
    void set_buttonstate1(std::uint64_t value) { words[0] = value; }
    void set_buttonstate2(std::uint64_t value) { words[1] = value; }
    void set_buttonstate3(std::uint64_t value) { words[2] = value; }
};

struct Step {
    std::uint64_t bits{};
    bool press{};
    bool hasButton{true};
    bool hasPitchDelta{true};
    bool hasYawDelta{true};
    bool hasAnalogFwd{};
    bool hasAnalogLeft{};
    float pitchDelta{1.5f};
    float yawDelta{-2.0f};
    float analogFwd{};
    float analogLeft{};
    std::uint64_t button() const { return bits; }
    bool pressed() const { return press; }
    void set_button(std::uint64_t value) { bits = value; }
    void clear_button() {
        bits = 0;
        hasButton = false;
    }
    void clear_pitch_delta() {
        hasPitchDelta = false;
        pitchDelta = 0.0f;
    }
    void clear_yaw_delta() {
        hasYawDelta = false;
        yawDelta = 0.0f;
    }
    bool has_analog_forward_delta() const { return hasAnalogFwd; }
    bool has_analog_left_delta() const { return hasAnalogLeft; }
    float analog_forward_delta() const { return analogFwd; }
    float analog_left_delta() const { return analogLeft; }
    void set_analog_forward_delta(float v) {
        hasAnalogFwd = true;
        analogFwd = v;
    }
    void set_analog_left_delta(float v) {
        hasAnalogLeft = true;
        analogLeft = v;
    }
};

struct Base {
    Buttons buttons{};
    bool hasAngles{true};
    Angle angles{};
    float fwd{};
    float left{};
    std::vector<Step> steps{};

    bool has_buttons_pb() const { return true; }
    const Buttons& buttons_pb() const { return buttons; }
    Buttons* mutable_buttons_pb() { return &buttons; }
    bool has_viewangles() const { return hasAngles; }
    const Angle& viewangles() const { return angles; }
    Angle* mutable_viewangles() {
        hasAngles = true;
        return &angles;
    }
    float forwardmove() const { return fwd; }
    float leftmove() const { return left; }
    void set_forwardmove(float v) { fwd = v; }
    void set_leftmove(float v) { left = v; }
    const auto& subtick_moves() const { return steps; }
    auto* mutable_subtick_moves() { return &steps; }
};

struct Command {
    struct {
        std::array<std::uint64_t, 3> m_pButtonStates{};
    } m_ButtonStates;
    Base payload{};
    std::vector<HistoryEntry> history{};
    int attack1{-1};
    int attack2{-1};

    bool has_base() const { return true; }
    const Base& base() const { return payload; }
    Base* mutable_base() { return &payload; }
    int input_history_size() const { return static_cast<int>(history.size()); }
    HistoryEntry* mutable_input_history(int idx) { return &history[static_cast<std::size_t>(idx)]; }
    int attack1_start_history_index() const { return attack1; }
    int attack2_start_history_index() const { return attack2; }
    void set_attack1_start_history_index(int index) { attack1 = index; }
    void set_attack2_start_history_index(int index) { attack2 = index; }
};

void Check(bool condition, const char* message) {
    if (!condition) {
        std::cerr << message << '\n';
        std::exit(1);
    }
}

bool Near(float a, float b, float eps = 1e-4f) {
    return std::fabs(a - b) <= eps;
}

} // namespace

int main() {
    {
        Command cmd;
        cmd.payload.hasAngles = false;
        const auto [pitch, yaw] = ReadAssistAngles(cmd.base());
        Check(std::isnan(pitch) && std::isnan(yaw), "missing viewangles are not a real aim sample");
        Check(!cmd.base().has_viewangles(), "reading missing viewangles does not create them");

        cmd.payload.hasAngles = true;
        Check(ReadAssistAngles(cmd.base()) == std::array{0.0f, 0.0f}, "explicit zero angles are valid");
        cmd.payload.angles = {-6.0f, 135.0f, 0.0f};
        Check(ReadAssistAngles(cmd.base()) == std::array{-6.0f, 135.0f}, "present pitch and yaw are unchanged");
    }

    // 1. Movement fix rotation tests.
    {
        float nf = 0.0f;
        float nl = 0.0f;
        RotateMoveForYawDelta(1.0f, 0.0f, 0.0f, 90.0f, nf, nl);
        Check(Near(nf, 0.0f) && Near(nl, -1.0f), "0->90 yaw turns forwardmove=+1 into leftmove=-1");

        Command cmd{};
        cmd.payload.angles.vy = 0.0f;
        cmd.payload.fwd = 1.0f;
        cmd.payload.left = 0.0f;
        Step forwardOnly{};
        forwardOnly.hasAnalogFwd = true;
        forwardOnly.analogFwd = 1.0f;
        forwardOnly.hasAnalogLeft = false;
        forwardOnly.analogLeft = 0.0f;
        cmd.payload.steps.push_back(forwardOnly);
        ApplyAssistAngles(cmd, 0.0f, 90.0f, true);
        Check(cmd.payload.steps[0].hasAnalogFwd && cmd.payload.steps[0].hasAnalogLeft,
              "0->90 yaw populates both subtick analog axes even when only forward was set");
        Check(Near(cmd.payload.steps[0].analogFwd, 0.0f) && Near(cmd.payload.steps[0].analogLeft, -1.0f),
              "0->90 yaw rotates single-axis subtick forward delta into left delta");

        RotateMoveForYawDelta(0.0f, 1.0f, 0.0f, 90.0f, nf, nl);
        Check(Near(nf, 1.0f) && Near(nl, 0.0f), "0->90 yaw turns leftmove=+1 into forwardmove=+1");

        RotateMoveForYawDelta(1.0f, -0.5f, 10.0f, -170.0f, nf, nl);
        Check(Near(nf, -1.0f) && Near(nl, 0.5f), "180 deg flip negates both movement axes");

        RotateMoveForYawDelta(std::numeric_limits<float>::quiet_NaN(), 1.0f, 0.0f, 90.0f, nf, nl);
        Check(nf == 0.0f && nl == 0.0f, "non-finite inputs reset move safely");
    }

    // 2. Angle & history synchronization with and without movement fix.
    {
        Command cmd;
        cmd.payload.angles = {5.0f, 0.0f, 1.0f};
        cmd.payload.fwd = 1.0f;
        cmd.payload.left = 0.0f;
        cmd.payload.steps = {
            Step{0, false, false, true, true, true, true, 1.0f, 2.0f, 1.0f, 0.0f},
        };
        cmd.history = {
            HistoryEntry{true, {1.0f, 2.0f, 0.0f}},
            HistoryEntry{false, {0.0f, 0.0f, 0.0f}},
            HistoryEntry{false, {0.0f, 0.0f, 0.0f}},
        };
        cmd.attack1 = 1;

        ApplyAssistAngles(cmd, -100.0f, 270.0f, true);
        Check(Near(cmd.payload.angles.vx, -89.0f) && Near(cmd.payload.angles.vy, -90.0f) && cmd.payload.angles.vz == 0.0f,
              "base angles clamped and wrapped");
        Check(Near(cmd.payload.fwd, 0.0f) && Near(cmd.payload.left, 1.0f),
              "movement fix rotates 0->-90 (270 wrapped) to +left");
        Check(!cmd.payload.steps[0].hasPitchDelta && !cmd.payload.steps[0].hasYawDelta,
              "subtick pitch/yaw deltas cleared");
        Check(Near(cmd.payload.steps[0].analogFwd, 0.0f) && Near(cmd.payload.steps[0].analogLeft, 1.0f),
              "subtick analog deltas rotated with movement fix");
        Check(Near(cmd.history[0].angles.vx, -89.0f) && Near(cmd.history[0].angles.vy, -90.0f),
              "existing history entry updated");
        Check(cmd.history[1].hasAngles && Near(cmd.history[1].angles.vx, -89.0f),
              "attack1 history entry written");
        Check(cmd.history[2].hasAngles && Near(cmd.history[2].angles.vy, -90.0f),
              "tail history entry written");

        // Verify movement fix off preserves forwardmove/leftmove.
        cmd.payload.fwd = 1.0f;
        cmd.payload.left = -0.25f;
        ApplyAssistAngles(cmd, 12.0f, 45.0f, false);
        Check(Near(cmd.payload.fwd, 1.0f) && Near(cmd.payload.left, -0.25f),
              "movement fix disabled leaves move untouched");
    }

    for (float yaw : {135.0f, std::numeric_limits<float>::quiet_NaN()}) {
        Command cmd;
        cmd.payload.angles = {2.0f, 32.0f, -5.0f};
        cmd.payload.fwd = -0.75f;
        cmd.payload.left = 0.25f;
        cmd.payload.steps.resize(2);
        cmd.payload.steps[0].set_analog_forward_delta(0.5f);
        cmd.payload.steps[1].set_analog_left_delta(-0.25f);
        cmd.history = {{true, {3.0f, 18.0f, -6.0f}}, {false}, {false}, {false}, {false}};
        cmd.attack1 = 2;
        cmd.attack2 = 3;

        ApplyAssistAngles(cmd, 110.0f, yaw, true, true);
        Check(cmd.payload.angles.x() == 89.0f && cmd.payload.angles.y() == 32.0f && cmd.payload.angles.z() == -5.0f,
              "pitch only clamps base pitch without replacing yaw or roll");
        Check(cmd.payload.fwd == -0.75f && cmd.payload.left == 0.25f, "pitch only ignores movement fix");
        for (const auto& step : cmd.payload.steps) {
            Check(!step.hasPitchDelta && step.hasYawDelta && step.yawDelta == -2.0f, "only pitch delta cleared");
        }
        const auto& steps = cmd.payload.steps;
        Check(steps[0].hasAnalogFwd && steps[0].analogFwd == 0.5f && !steps[0].hasAnalogLeft &&
              steps[1].hasAnalogLeft && steps[1].analogLeft == -0.25f && !steps[1].hasAnalogFwd,
              "pitch only preserves subtick analog axis values and presence");
        Check(cmd.history[0].angles.y() == 18.0f && cmd.history[0].angles.z() == -6.0f,
              "pitch only preserves existing history yaw and roll");
        for (auto i : {0u, 2u, 3u, 4u}) {
            Check(cmd.history[i].hasAngles && cmd.history[i].angles.x() == 89.0f,
                  "pitch reaches existing, attack and final history entries");
        }
        for (auto i : {2u, 3u, 4u}) {
            Check(cmd.history[i].angles.y() == 32.0f && cmd.history[i].angles.z() == -5.0f,
                  "new attack and final history angles inherit base yaw and roll");
        }
        Check(!cmd.history[1].hasAngles, "unselected history entry left absent");
        ApplyAssistAngles(cmd, std::numeric_limits<float>::infinity(), yaw, true, true);
        Check(cmd.payload.angles.x() == 89.0f, "non-finite pitch is ignored even in pitch-only mode");
    }

    // 3. Button injection, release cleanup, allowed mask, and denial precedence.
    {
        Command cmd;
        cmd.m_ButtonStates.m_pButtonStates = {0, primary, 0};
        cmd.payload.buttons.words = {0, primary, 0};
        cmd.payload.steps = {
            Step{primary | jump, false, true},
            Step{use, true, true},
        };
        cmd.history = {HistoryEntry{}, HistoryEntry{}};

        ApplyAssistButtons(cmd, primary | duck | jump | use, secondary, 0, primary, secondary);
        Check((cmd.m_ButtonStates.m_pButtonStates[0] & (primary | duck)) == (primary | duck),
              "injects allowed primary+duck into live button state");
        Check((cmd.m_ButtonStates.m_pButtonStates[0] & (jump | use)) == 0,
              "ignores disallowed jump/use injection");
        Check((cmd.m_ButtonStates.m_pButtonStates[1] & primary) == 0,
              "clears stale changed bit on injected buttons");
        Check((cmd.payload.buttons.words[0] & (primary | duck)) == (primary | duck),
              "injects allowed bits into buttons_pb");
        Check(cmd.payload.steps[0].bits == jump,
              "strips injected primary bit from conflicting release subtick step while keeping jump");
        Check(cmd.payload.steps[1].bits == use, "preserves unrelated subtick steps");
        Check(cmd.attack1 == 1, "sets attack1 history index to last history entry when previously -1");

        // Suppression veto precedence: primary suppressed -> cannot be injected!
        Command vetoed;
        vetoed.history = {HistoryEntry{}};
        ApplyAssistButtons(vetoed, primary | duck, 0, primary, primary, secondary);
        Check((vetoed.m_ButtonStates.m_pButtonStates[0] & primary) == 0,
              "suppressed attack mask blocks primary injection");
        Check((vetoed.m_ButtonStates.m_pButtonStates[0] & duck) == duck,
              "non-suppressed duck still allowed");
        Check(vetoed.attack1 == -1, "suppressed primary does not arm attack1 history");
    }

    // 4. AttackPolicies attaches once and detaches only when all three policies are cleared.
    {
        AttackPolicies policies;
        int attaches = 0;
        int detaches = 0;
        const auto attach = [&] {
            ++attaches;
            return true;
        };
        const auto detach = [&] {
            ++detaches;
            return true;
        };
        const auto dummyAssist = +[](std::int32_t, std::uint64_t, std::uint64_t, float&, float&, std::uint64_t&,
                                     std::uint64_t&) -> std::uint32_t { return 0; };
        Check(policies.SetAssist(dummyAssist, attach, detach), "attach assist");
        Check(attaches == 1 && detaches == 0 && static_cast<bool>(policies), "assist triggers single attach");
        Check(policies.SetFilter([](std::int32_t, std::uint64_t) -> std::uint64_t { return 0; }, attach, detach),
              "set filter shares attach");
        Check(attaches == 1 && detaches == 0, "filter does not re-attach");
        Check(policies.SetAssist(nullptr, attach, detach), "clear assist while filter active");
        Check(attaches == 1 && detaches == 0 && static_cast<bool>(policies), "does not detach while filter active");
        Check(policies.SetFilter(nullptr, attach, detach), "clear last policy");
        Check(attaches == 1 && detaches == 1 && !static_cast<bool>(policies), "detaches once all policies cleared");
    }

    // 5. Synthesized primary attack detection, recipient restoration, and scope nesting.
    {
        Check(IsSynthesizedPrimaryAttack(0, 0, kAssistApplyButtons, primary, 0),
              "detects server-synthesized primary fire when raw primary was absent");
        Check(!IsSynthesizedPrimaryAttack(primary, 0, kAssistApplyButtons, primary, 0),
              "manual primary fire is not treated as synthesized");
        Check(!IsSynthesizedPrimaryAttack(0, primary, kAssistApplyButtons, primary, 0),
              "suppressed primary is not treated as synthesized");
        Check(!IsSynthesizedPrimaryAttack(0, 0, kAssistApplyButtons, primary, primary),
              "cleared primary is not treated as synthesized");
        Check(!IsSynthesizedPrimaryAttack(0, 0, kAssistApplyAngles, primary, 0),
              "missing apply-buttons flag is not treated as synthesized");

        std::int32_t count = 0;
        std::uint64_t mask = 0;
        RestoreFireBulletsRecipient(6, count, mask);
        Check(count == 7 && mask == (std::uint64_t{1} << 6),
              "empty recipient filter expands count to shooterSlot + 1");

        count = 6;
        mask = 0b00111111ULL;
        RestoreFireBulletsRecipient(6, count, mask);
        Check(count == 7 && mask == 0b01111111ULL,
              "highest slot extends clientCount beyond bots");

        count = 10;
        mask = std::uint64_t{1} << 9;
        RestoreFireBulletsRecipient(1, count, mask);
        Check(count == 10 && mask == ((std::uint64_t{1} << 9) | (std::uint64_t{1} << 1)),
              "lower slot preserves existing higher clientCount");

        count = -1;
        mask = 0;
        RestoreFireBulletsRecipient(2, count, mask);
        Check(count == -1 && mask == (std::uint64_t{1} << 2),
              "broadcast sentinel count (-1) remains -1");

        count = 3;
        mask = 0b111ULL;
        RestoreFireBulletsRecipient(-1, count, mask);
        RestoreFireBulletsRecipient(64, count, mask);
        Check(count == 3 && mask == 0b111ULL,
              "invalid shooter slots are ignored");

        SynthesizedAttackScopeStack stack;
        Check(stack.Empty() && stack.ActiveSlot() == -1, "stack starts empty");
        stack.Push(6);
        Check(!stack.Empty() && stack.ActiveSlot() == 6, "top reflects pushed synthesized slot");
        stack.SetTop(3);
        Check(stack.ActiveSlot() == 3, "SetTop updates current frame slot");
        stack.Push(-1);
        Check(stack.ActiveSlot() == -1, "nested frame shadows outer slot");
        stack.Pop();
        Check(stack.ActiveSlot() == 3, "popping nested frame restores outer slot");
        stack.Pop();
        Check(stack.Empty() && stack.ActiveSlot() == -1, "balanced pop returns to empty");

        // Simulating >kCapacity unbalanced pushes (mid-command detaches) must recover cleanly via Reset().
        for (int i = 0; i < SynthesizedAttackScopeStack::kCapacity + 4; ++i) {
            stack.Push(i % 64);
        }
        Check(stack.ActiveSlot() == -1, "overflowed stack reports inactive slot until reset");
        stack.Reset();
        Check(stack.Empty() && stack.ActiveSlot() == -1, "Reset clears leaked depth");
        stack.Push(5);
        Check(stack.ActiveSlot() == 5, "stack records active slot again after Reset");
        stack.Pop();
        Check(stack.Empty(), "post-Reset pop returns to empty");
    }

    return 0;
}
