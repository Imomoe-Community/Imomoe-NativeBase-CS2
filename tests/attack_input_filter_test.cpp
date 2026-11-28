// Copyright (C) 2026 Mai Ooizumi
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "target_attack_policy.hpp"

#include <array>
#include <cstdlib>
#include <iostream>

namespace {

using namespace funrounds::native::detail;
constexpr std::uint64_t primary = 1ULL << 0;
constexpr std::uint64_t secondary = 1ULL << 11;
constexpr std::uint64_t attack = primary | secondary;
constexpr std::uint64_t other = 1ULL << 5;

struct Buttons {
    std::array<std::uint64_t, 3> words{attack | other, attack | other, attack | other};
    std::uint64_t buttonstate1() const { return words[0]; }
    std::uint64_t buttonstate2() const { return words[1]; }
    std::uint64_t buttonstate3() const { return words[2]; }
    void set_buttonstate1(std::uint64_t value) { words[0] = value; }
    void set_buttonstate2(std::uint64_t value) { words[1] = value; }
    void set_buttonstate3(std::uint64_t value) { words[2] = value; }
};

struct Step {
    std::uint64_t bits;
    bool press;
    bool hasButton{true};
    std::uint64_t button() const { return bits; }
    bool pressed() const { return press; }
    void set_button(std::uint64_t value) { bits = value; }
    void clear_button() { bits = 0; hasButton = false; }
};

struct Base {
    Buttons buttons;
    std::array<Step, 4> steps{{{primary, true}, {primary, false}, {secondary | other, true}, {other, false}}};
    bool has_buttons_pb() const { return true; }
    const Buttons& buttons_pb() const { return buttons; }
    Buttons* mutable_buttons_pb() { return &buttons; }
    const auto& subtick_moves() const { return steps; }
    auto* mutable_subtick_moves() { return &steps; }
};

struct Command {
    struct {
        std::array<std::uint64_t, 3> m_pButtonStates{attack | other, attack | other, attack | other};
    } m_ButtonStates;
    Base payload;
    int attack1{7};
    int attack2{9};
    bool has_base() const { return true; }
    const Base& base() const { return payload; }
    Base* mutable_base() { return &payload; }
    void set_attack1_start_history_index(int index) { attack1 = index; }
    void set_attack2_start_history_index(int index) { attack2 = index; }
};

void Check(bool condition, const char* message) {
    if (!condition) { std::cerr << message << '\n'; std::exit(1); }
}

} // namespace

int main() {
    Command taps;
    taps.m_ButtonStates.m_pButtonStates[0] = other;
    taps.m_ButtonStates.m_pButtonStates[2] = 0;
    taps.payload.buttons.words[0] = secondary; // Active only in protobuf.
    taps.payload.buttons.words[2] = 0;
    taps.payload.steps[2].press = false;       // Release edges are not presses.
    Check(RawAttackButtons(taps, attack) == (attack | other), "subtick tap and protobuf active bit");
    taps.payload.steps[0].press = false;
    Check(RawAttackButtons(taps, attack) == (secondary | other), "ignore change words and release edges");
    taps.payload.buttons.words[0] = 0;
    taps.m_ButtonStates.m_pButtonStates[0] |= primary;
    Check(RawAttackButtons(taps, attack) == (primary | other), "live held attack");
    taps.m_ButtonStates.m_pButtonStates[0] = 0;
    taps.m_ButtonStates.m_pButtonStates[2] = primary | other;
    taps.payload.buttons.words[2] = secondary | other;
    Check(RawAttackButtons(taps, attack) == attack, "live and serialized tap words add only attack bits");

    for (const auto mask : {primary, secondary, attack}) {
        Command cmd;
        StripAttackButtons(cmd, mask, primary, secondary);
        const auto remaining = (attack | other) & ~mask;
        for (auto word : cmd.m_ButtonStates.m_pButtonStates) Check(word == remaining, "live button words");
        for (auto word : cmd.payload.buttons.words) Check(word == remaining, "serialized button words");
        Check(cmd.payload.steps[0].button() == (primary & ~mask) &&
              cmd.payload.steps[0].hasButton == !(mask & primary), "primary press");
        Check(cmd.payload.steps[1].button() == (primary & ~mask) &&
              cmd.payload.steps[1].hasButton == !(mask & primary), "primary release");
        Check(cmd.payload.steps[2].button() == ((secondary | other) & ~mask) &&
              cmd.payload.steps[2].hasButton && cmd.payload.steps[2].pressed(), "mixed secondary press");
        Check(cmd.payload.steps[3].button() == other, "unrelated subtick input");
        Check(cmd.attack1 == ((mask & primary) ? -1 : 7), "primary history");
        Check(cmd.attack2 == ((mask & secondary) ? -1 : 9), "secondary history");
    }

    AttackPolicies policies;
    const auto success = [] { return true; };
    Check(policies.SetBlock([](std::int32_t pawn) { return pawn == 17; }, success, success), "legacy callback");
    Check(policies.SetFilter([](std::int32_t pawn, std::uint64_t raw) {
        Check((pawn == 17 || pawn == 18) && raw == (attack | other), "selector gets original raw mask");
        return secondary | other;
    }, success, success), "selective callback");
    Check(policies.SuppressionMask(17, attack | other, attack) == attack, "union of both callbacks");
    Check(policies.SuppressionMask(18, attack | other, attack) == secondary, "ignore non-attack return bits");
}
