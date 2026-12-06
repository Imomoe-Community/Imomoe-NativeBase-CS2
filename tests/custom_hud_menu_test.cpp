// Copyright (C) 2026 Mai Ooizumi
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "custom_hud_menu_page.hpp"
#include "hud_leases.hpp"

#include <iostream>
#include <stdexcept>
#include <vector>

using namespace funrounds::native::detail;

namespace {

bool ReapLostSessions(const MenuHudPage& page) {
    MenuHudDisplays displays;
    HudLeases leases;
    constexpr HudConnection closed{0, 1, 1, 10};
    constexpr HudConnection replaced{1, 2, 1, 11};
    constexpr HudConnection steady{2, 3, 1, 12};
    constexpr HudConnection reused{3, 4, 1, 13};
    std::array<std::uint32_t, 4> active{4, 7, 9, 10};
    std::map<std::uint32_t, std::string_view> types{{4, "custom_hud"}, {7, "custom_hud"}, {8, "custom_hud"},
                                                    {9, ""}, {10, "custom_hud"}};
    std::string_view defaultType = "CUSTOM_HUD";
    const auto getMenu = [&](int slot) { return active.at(static_cast<std::size_t>(slot)); };
    const auto menuType = [&](std::uint32_t menu) { return types.at(menu); };
    const auto sessionMode = [&](int slot, std::uint32_t menu) {
        return MenuHudSessionMode(slot, menu, getMenu, menuType, [&] { return defaultType; });
    };
    const auto ownsSession = [&](int slot, std::uint32_t menu) {
        return sessionMode(slot, menu).has_value();
    };
    bool valid = true;
    const auto close = [&](std::uint64_t hud) {
        const auto lease = leases.Take(HudId{hud});
        valid = valid && lease && !displays.Current(lease->connection.slot);
    };
    const auto open = [&](HudConnection connection, std::uint32_t menu, std::uint32_t hud) {
        if (!leases.Add({HudId{hud}, HudOwnerId{1}, connection, 2, 2,
                        static_cast<std::int32_t>(hud), hud, true})) return false;
        displays.ShowPage(connection.slot, menu, page, MenuHudMode::Interactive, true,
                           [hud] { return std::uint64_t{hud}; },
                           [](auto, auto&) { return true; }, close, [&] { valid = false; });
        const auto* display = displays.Current(connection.slot);
        return valid && display && display->hud == hud && display->menu == menu &&
               leases.CaptureFor(connection) == HudId{hud};
    };
    if (!open(closed, 4, 201) || !open(replaced, 7, 202) ||
        !open(steady, 9, 203) || !open(reused, 10, 205)) return false;

    // Changing the SDK menu type bypasses our close callback. One SDK session
    // ends, another changes IDs, and a third is redisplayed as chat with its original ID.
    active[0] = 0;
    active[1] = 8;
    types.at(10) = "chat"; // SetMenuType(10, "chat"), followed by DisplayMenu(10, 3).
    if (ownsSession(3, 10) || !ownsSession(2, 9)) return false;
    const auto reap = [&](int, const MenuHudDisplays::Display& display) { close(display.hud); };
    displays.ReapLost(ownsSession, reap);
    if (!valid || displays.Current(0) || displays.Current(1) || leases.Find(HudId{201}) ||
        leases.Find(HudId{202}) || leases.CaptureFor(closed) || leases.CaptureFor(replaced) ||
        !displays.Current(2) || leases.CaptureFor(steady) != HudId{203} ||
        displays.Current(3) || leases.Find(HudId{205}) || leases.CaptureFor(reused) ||
        active[3] != 10 || types.at(10) != "chat" ||
        active[1] != 8 || !open(replaced, 8, 204)) return false;

    defaultType = "CUSTOM_HUD_PASSIVE";
    if (sessionMode(2, 9) != MenuHudMode::Passive) return false;
    defaultType = "chat";
    displays.ReapLost(ownsSession, reap);
    return valid && displays.Current(1) && leases.CaptureFor(replaced) == HudId{204} &&
           !displays.Current(2) && !leases.CaptureFor(steady) && active[2] == 9 && active[3] == 10;
}

} // namespace

int main() {
    auto first = MenuHudPage::Make(18, 0, 8, false, true, true, false);
    auto second = MenuHudPage::Make(18, 8, 8, true, true, true, false);
    auto last = MenuHudPage::Make(18, 16, 8, true, false, false, true);
    if (!first || !second || !last) return 1;
    if (!ReapLostSessions(*first)) {
        std::cerr << "Losing the SDK session must release only the old HUD and its capture\n";
        return 1;
    }
    constexpr auto mode = MenuHudMode::Interactive;
    first->selectable[7] = second->selectable[0] = last->selectable[1] = true;
    if (first->Resolve("Item8", mode) != MenuHudSelection{MenuHudAction::Item, 7} ||
        second->Resolve("Item1", mode) != MenuHudSelection{MenuHudAction::Item, 8} ||
        last->Resolve("Item2", mode) != MenuHudSelection{MenuHudAction::Item, 17} ||
        last->Resolve("Item1", mode) || last->Resolve("Item3", mode) || last->Resolve("Next", mode) || first->Resolve("Previous", mode) ||
        first->Resolve("Item01", mode) || first->Resolve("Item0", mode) ||
        first->Resolve("Close", mode) != MenuHudSelection{MenuHudAction::Exit} ||
        last->Resolve("Back", mode) != MenuHudSelection{MenuHudAction::Back} ||
        last->Resolve("Close", mode) ||
        MenuHudPage::Make(18, 0, 0, false, false, true, false) ||
        MenuHudPage::Make(18, 0, 9, false, true, true, false)) {
        std::cerr << "HUD rows or navigation do not map to the SDK page\n";
        return 1;
    }

    MenuHudDisplays displays;
    std::vector<std::uint64_t> events;
    auto close = [&](std::uint64_t hud) { events.push_back(hud); };
    auto fallback = [&] { events.push_back(0); };
    auto success = [](auto, auto&) { return true; };
    auto id = [](std::uint64_t hud) { return [hud] { return hud; }; };
    displays.ShowPage(0, 4, *first, MenuHudMode::Interactive, true, id(101), success, close, fallback);
    const auto* old = displays.Current(0);
    if (!old || old->menu != 4 || old->hud != 101 || old->page.offset != 0 || displays.Take(0, 9)) {
        std::cerr << "HUD display did not bind to its SDK session\n";
        return 1;
    }
    const auto revision = old->revision;
    displays.ShowPage(0, 4, *first, MenuHudMode::Interactive, true, id(0), success, close, fallback);
    const auto* current = displays.Current(0);
    if (!current || current->hud != 101 || current->revision != revision + 1 ||
        current->page.offset != 0 || !events.empty()) {
        std::cerr << "Same-page redraw must reuse the HUD and advance its revision\n";
        return 1;
    }
    displays.ShowPage(0, 6, *first, MenuHudMode::Interactive, true, id(102), success, close, fallback);
    current = displays.Current(0);
    if (!current || current->menu != 6 || current->hud != 102 || current->page.offset != 0 ||
        current->revision != revision + 2 || events != std::vector<std::uint64_t>{101}) {
        std::cerr << "Changing menus at the same offset must still replace the HUD\n";
        return 1;
    }

    events.clear();
    displays.ShowPage(1, 8, *first, MenuHudMode::Interactive, true, id(0), success, close, fallback);
    displays.ShowPage(1, 8, *first, MenuHudMode::Interactive, true, id(103),
                      [](auto, auto&) { return false; }, close, fallback);
    displays.ShowPage(1, 8, *first, MenuHudMode::Interactive, true, id(104), [](auto, auto&) -> bool {
        throw std::runtime_error("render failed");
    }, close, fallback);
    if (displays.Current(1) || events != std::vector<std::uint64_t>{0, 103, 0, 104, 0}) {
        std::cerr << "HUD open failures must close the partial entity before fallback\n";
        return 1;
    }

    events.clear();
    displays.ShowPage(1, 7, *first, MenuHudMode::Interactive, true, id(105), success, close, fallback);
    std::vector<int> matchingSlots;
    displays.ForEachMenu(7, [&](int slot, const MenuHudDisplays::Display& display) {
        matchingSlots.push_back(slot);
        if (display.hud != 105) events.push_back(999);
    });
    if (matchingSlots != std::vector<int>{1} ||
        FormatMenuHudSubtitle(1, 3, "") != "1 / 3" ||
        FormatMenuHudSubtitle(2, 3, "28s") != "2 / 3 \xC2\xB7 28s" ||
        CombineMenuHudSubtitleSuffix("", "20s") != "20s" ||
        CombineMenuHudSubtitleSuffix("Extra", "") != "Extra" ||
        CombineMenuHudSubtitleSuffix("Extra", "20s") != "Extra \xC2\xB7 20s") {
        std::cerr << "Subtitle formatting or active menu enumeration mismatched\n";
        return 1;
    }
    displays.Shutdown([&](int slot, std::uint32_t menu) {
        events.push_back(displays.Current(slot) ? 0 : menu);
    }, close);
    if (events != std::vector<std::uint64_t>{102, 6, 105, 7} ||
        displays.Current(0) || displays.Current(1)) {
        std::cerr << "Provider shutdown must retire HUDs before ending SDK sessions\n";
        return 1;
    }
}
