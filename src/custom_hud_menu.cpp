// Copyright (C) 2026 Mai Ooizumi
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "custom_hud.hpp"
#include "custom_hud_menu_page.hpp"
#include "hud_leases.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <format>
#include <set>
#include <vector>
#include <s2sdk/s2sdk.hpp>

namespace funrounds::native::detail {
namespace {

constexpr auto kLayout = "panorama/layout/custom_game/imomoe_ui/menu.vxml_c";
constexpr auto kStyle = "panorama/styles/custom_game/imomoe_ui/menu.vcss_c";
using s2sdk::MenuCancelReason;
using s2sdk::MenuItemStyle;

struct FooterToggle {
    plg::string label;
    bool checked;
    CustomHudMenuToggleCallback onToggle;
    std::uint64_t revision;
};

struct MenuHudBackend {
    MenuHudMode mode;
    const char* name;
    bool registered{};
};

struct MenuTimeoutState {
    std::uint32_t menu{};
    std::uint64_t deadlineMs{};
    std::int32_t lastSeconds{-1};
};

MenuHudDisplays g_displays;
std::map<std::uint32_t, FooterToggle> g_toggles;
std::map<std::uint32_t, plg::string> g_subtitles;
std::map<std::uint32_t, plg::string> g_passiveHints;
std::map<std::uint32_t, std::set<std::string>> g_rootClasses;
std::map<std::uint32_t, std::int32_t> g_timeouts;
std::map<int, MenuTimeoutState> g_slotTimeouts;
std::uint64_t g_toggleRevision{};
std::uint64_t g_owner{};
std::array g_backends{
    MenuHudBackend{MenuHudMode::Interactive, kMenuHudType},
    MenuHudBackend{MenuHudMode::Passive, kMenuHudPassiveType},
};
bool g_stopping{};

std::optional<MenuHudMode> SessionMode(int slot, std::uint32_t menu) {
    const auto mode = MenuHudSessionMode(slot, menu, s2sdk::GetClientMenu, s2sdk::GetMenuType, s2sdk::GetDefaultMenuType);
    if (mode && std::ranges::any_of(g_backends, [&](const auto& backend) {
            return backend.registered && backend.mode == *mode;
        })) return mode;
    return std::nullopt;
}

bool OwnsSession(int slot, std::uint32_t menu) {
    return SessionMode(slot, menu).has_value();
}

void Cancel(int slot, std::uint32_t menu, MenuCancelReason reason) {
    if (OwnsSession(slot, menu)) s2sdk::CancelClientMenu(slot, reason);
}

void ClearUnusedMenuState(std::uint32_t menu) {
    if (!g_displays.HasMenu(menu)) {
        g_toggles.erase(menu);
        g_subtitles.erase(menu);
        g_passiveHints.erase(menu);
        g_rootClasses.erase(menu);
        g_timeouts.erase(menu);
    }
}

void CloseMenu(std::uint32_t menu, int slot) {
    const auto hud = g_displays.Take(slot, menu);
    g_slotTimeouts.erase(slot);
    ClearUnusedMenuState(menu);
    if (hud) HudClose(hud);
}

std::string CountdownSuffix(int slot, std::uint32_t menu) {
    const auto it = g_slotTimeouts.find(slot);
    if (it == g_slotTimeouts.end() || it->second.menu != menu || it->second.lastSeconds < 0) return {};
    return std::to_string(it->second.lastSeconds) + "s";
}

plg::string FormattedSubtitle(std::uint32_t menu, int offset, int slot) {
    const int pagination = s2sdk::GetMenuPagination(menu);
    const int number = pagination > 0 ? offset / pagination + 1 : 1;
    const int count = s2sdk::GetMenuItemsCount(menu);
    const int pages = pagination > 0 && count > 0 ? (count - 1) / pagination + 1 : 1;
    const auto it = g_subtitles.find(menu);
    const std::string_view manual = it != g_subtitles.end() ? std::string_view(it->second.data(), it->second.size()) : std::string_view{};
    const auto countdown = CountdownSuffix(slot, menu);
    return plg::string(FormatMenuHudSubtitle(number, pages, CombineMenuHudSubtitleSuffix(manual, countdown)));
}

template<class Fn>
void ForActiveMenuDisplays(std::uint32_t menu, Fn&& fn) {
    std::vector<std::pair<int, MenuHudDisplays::Display>> active;
    g_displays.ForEachMenu(menu, [&](int slot, const MenuHudDisplays::Display& display) {
        active.emplace_back(slot, display);
    });
    for (const auto& [slot, display] : active) {
        if (!OwnsSession(slot, menu)) continue;
        const auto* current = g_displays.Current(slot);
        if (!current || current->hud != display.hud || current->menu != menu) continue;
        fn(slot, *current);
    }
}

bool ValidRootClassName(const plg::string& className) {
    const std::string_view view(className.data(), className.size());
    if (view.empty() || view.find('\0') != std::string_view::npos || view == "hidden" || view == "passive") return false;
    return std::ranges::none_of(view, [](unsigned char ch) { return std::isspace(ch) != 0; });
}

plg::string PassiveHintText(std::uint32_t menu, bool zh) {
    if (const auto it = g_passiveHints.find(menu); it != g_passiveHints.end()) return it->second;
    return plg::string{zh ? "输入 !vote 捕获鼠标投票" : "Type !vote to vote"};
}

bool RenderControls(std::uint64_t hud, std::uint32_t menu, MenuHudPage& page,
                    MenuHudMode mode, bool captured, bool zh) {
    const auto closeAction = page.CloseAction(mode);
    const auto closeText = closeAction == MenuHudAction::Release ? (zh ? "收起鼠标" : "Release") : (zh ? "关闭" : "Close");
    const auto toggle = g_toggles.find(menu);
    const bool showToggle = captured && toggle != g_toggles.end();
    page.footerRevision = 0;
    if (!HudSetText(hud, "BackText", "back", zh ? "返回" : "Back") ||
        !HudSetText(hud, "CloseText", "close", closeText) ||
        !HudSetClass(hud, "MenuRoot", "passive", !captured) ||
        (!captured && !HudSetText(hud, "PassiveHint", "passive_hint", PassiveHintText(menu, zh))) ||
        !HudSetClass(hud, "PassiveHint", "hidden", captured) ||
        !HudSetClass(hud, "Previous", "hidden", !captured || !page.previous) ||
        !HudSetClass(hud, "Next", "hidden", !captured || !page.next) ||
        !HudSetClass(hud, "Back", "hidden", !captured || !page.back) ||
        !HudSetClass(hud, "Close", "hidden", !captured || !closeAction) ||
        (showToggle && (!HudSetText(hud, "FooterToggleText", "footer_toggle", toggle->second.label) ||
                        !HudSetClass(hud, "FooterToggle", "checked", toggle->second.checked))) ||
        !HudSetClass(hud, "FooterToggle", "hidden", !showToggle)) {
        return false;
    }
    if (const auto classes = g_rootClasses.find(menu); classes != g_rootClasses.end()) {
        for (const auto& cls : classes->second) {
            if (!HudSetClass(hud, "MenuRoot", plg::string(cls), true)) return false;
        }
    }
    if (showToggle) page.footerRevision = toggle->second.revision;
    return true;
}

bool Render(std::uint64_t hud, std::uint32_t menu, int slot, MenuHudPage& page, MenuHudMode mode, bool captured) {
    const bool zh = s2sdk::GetClientLanguageCode(slot).starts_with("zh");
    if (!HudSetText(hud, "Title", "title", s2sdk::GetMenuTitle(menu)) ||
        !HudSetText(hud, "Subtitle", "subtitle", FormattedSubtitle(menu, page.offset, slot)) ||
        !HudSetText(hud, "PreviousText", "previous", zh ? "上一页" : "Previous") ||
        !HudSetText(hud, "NextText", "next", zh ? "下一页" : "Next")) {
        return false;
    }

    const int cursor = s2sdk::GetClientMenuCursor(slot);
    for (int row = 0; row < page.rows; ++row) {
        const int item = page.offset + row;
        const auto style = s2sdk::GetMenuItemStyle(menu, item);
        const bool selectable = style == MenuItemStyle::Default;
        page.selectable[static_cast<std::size_t>(row)] = selectable;
        const plg::string button(std::format("Item{}", row + 1));
        if (!HudSetText(hud, plg::string(std::format("ItemText{}", row + 1)),
                       plg::string(std::format("item_{}", row + 1)),
                       style == MenuItemStyle::Spacer ? plg::string{} : s2sdk::GetMenuItemDisplay(menu, item)) ||
            !HudSetClass(hud, button, "disabled", !selectable) ||
            !HudSetClass(hud, button, "spacer", style == MenuItemStyle::Spacer) ||
            !HudSetClass(hud, button, "selected", selectable && item == cursor) ||
            !HudSetClass(hud, button, "hidden", false)) {
            return false;
        }
    }
    for (int row = page.rows; row < kMenuHudRows; ++row) {
        const plg::string button(std::format("Item{}", row + 1));
        if (!HudSetText(hud, plg::string(std::format("ItemText{}", row + 1)),
                       plg::string(std::format("item_{}", row + 1)), "") ||
            !HudSetClass(hud, button, "disabled", false) ||
            !HudSetClass(hud, button, "spacer", false) ||
            !HudSetClass(hud, button, "selected", false) ||
            !HudSetClass(hud, button, "hidden", true)) {
            return false;
        }
    }
    return RenderControls(hud, menu, page, mode, captured, zh) &&
           SetCaptureForHud(hud, captured, false) &&
           HudSetClass(hud, "MenuRoot", "hidden", false);
}

void DisplayMenu(std::uint32_t menu, int slot);

void RenewTimeout(int slot, std::uint32_t menu, std::uint64_t hud, int offset) {
    const auto timeoutIt = g_timeouts.find(menu);
    if (timeoutIt == g_timeouts.end()) return;
    const auto seconds = timeoutIt->second;
    const auto deadlineMs = MenuHudNowMs() + static_cast<std::uint64_t>(seconds) * 1000ULL;
    auto& state = g_slotTimeouts[slot];
    const bool changed = state.menu != menu || state.lastSeconds != seconds;
    state = MenuTimeoutState{menu, deadlineMs, seconds};
    if (changed) (void)HudSetText(hud, "Subtitle", "subtitle", FormattedSubtitle(menu, offset, slot));
}

void Clicked(std::uint64_t hud, int slot, const plg::string& button) {
    const auto* display = g_displays.Current(slot);
    if (!display || display->hud != hud || !display->captured) return;
    const auto menu = display->menu;
    if (!OwnsSession(slot, menu)) {
        CloseMenu(menu, slot);
        return;
    }
    if (display->page.offset != s2sdk::GetClientMenuOffset(slot)) return;
    if (button == "FooterToggle") {
        if (const auto toggle = g_toggles.find(menu);
            toggle != g_toggles.end() && display->page.footerRevision == toggle->second.revision) {
            RenewTimeout(slot, menu, hud, display->page.offset);
            const auto onToggle = toggle->second.onToggle;
            try {
                onToggle(slot, menu);
            } catch (...) {
                s2sdk::PrintToServer("[Imomoe NativeBase] custom_hud footer toggle callback threw");
            }
        }
        return;
    }
    const auto selection = display->page.Resolve(std::string_view(button.data(), button.size()), display->mode);
    if (!selection) return;
    switch (selection->action) {
    case MenuHudAction::Item: {
        if (!s2sdk::IsMenuItemSelectable(menu, selection->item)) return;
        const auto revision = display->revision;
        RenewTimeout(slot, menu, hud, display->page.offset);
        s2sdk::SetClientMenuCursor(slot, selection->item);
        if (s2sdk::SelectMenuItem(slot, selection->item)) {
            const auto* active = g_displays.Current(slot);
            if (active && active->revision == revision) DisplayMenu(menu, slot);
        }
        break;
    }
    case MenuHudAction::Previous:
        RenewTimeout(slot, menu, hud, display->page.offset);
        s2sdk::MenuPrevPage(slot);
        break;
    case MenuHudAction::Next:
        RenewTimeout(slot, menu, hud, display->page.offset);
        s2sdk::MenuNextPage(slot);
        break;
    case MenuHudAction::Exit:
        Cancel(slot, menu, MenuCancelReason::Exit);
        break;
    case MenuHudAction::Back:
        Cancel(slot, menu, MenuCancelReason::ExitBack);
        break;
    case MenuHudAction::Release:
        SetMenuHudCapture(slot, menu, false);
        break;
    }
}

void HudRetired(std::uint64_t hud, int slot, int reason) {
    if (const auto* display = g_displays.Current(slot); display && display->hud == hud) {
        const auto menu = display->menu;
        g_displays.Take(slot, menu);
        g_slotTimeouts.erase(slot);
        ClearUnusedMenuState(menu);
        Cancel(slot, menu, static_cast<HudCloseReason>(reason) == HudCloseReason::Replaced
            ? MenuCancelReason::Interrupted : MenuCancelReason::Destroyed);
    }
}

void DisplayMenu(std::uint32_t menu, int slot) {
    // Start or Select handlers can replace the display or change its type.
    const auto mode = SessionMode(slot, menu);
    if (!mode) {
        CloseMenu(menu, slot);
        return;
    }
    const char* failure = "backend is stopping or the SDK page exceeds eight rows";
    const auto fallback = [&] {
        s2sdk::PrintToServer(plg::string(std::format(
            "[Imomoe NativeBase] custom_hud menu {} slot {}: {}", menu, slot, failure)));
        g_slotTimeouts.erase(slot);
        Cancel(slot, menu, MenuCancelReason::Interrupted);
    };
    const int offset = s2sdk::GetClientMenuOffset(slot);
    const auto page = MenuHudPage::Make(s2sdk::GetMenuItemsCount(menu), offset, s2sdk::GetMenuPagination(menu),
                                       s2sdk::ClientMenuHasPrevPage(slot), s2sdk::ClientMenuHasNextPage(slot),
                                       s2sdk::GetMenuExitButton(menu), s2sdk::GetMenuExitBackButton(menu));
    if (g_stopping || !page) {
        if (const auto* display = g_displays.Current(slot)) CloseMenu(display->menu, slot);
        fallback();
        return;
    }

    if (const auto timeoutIt = g_timeouts.find(menu); timeoutIt != g_timeouts.end()) {
        const auto slotIt = g_slotTimeouts.find(slot);
        if (slotIt == g_slotTimeouts.end() || slotIt->second.menu != menu) {
            const auto seconds = timeoutIt->second;
            g_slotTimeouts[slot] = MenuTimeoutState{
                menu, MenuHudNowMs() + static_cast<std::uint64_t>(seconds) * 1000ULL, seconds};
        }
    } else {
        g_slotTimeouts.erase(slot);
    }

    const auto* previous = g_displays.Current(slot);
    const auto previousMenu = previous ? previous->menu : menu;
    const bool captured = previous && previous->menu == menu && previous->mode == *mode ?
                          previous->captured : *mode == MenuHudMode::Interactive;
    g_displays.ShowPage(slot, menu, *page, *mode, captured, [&] {
        // Verify both server-mounted resources before opening a HUD. The consumer
        // is responsible for confirming client availability before choosing this type.
        failure = "compiled menu layout or stylesheet is not mounted on the server";
        if (s2sdk::ReadFileVPK(kLayout, "GAME").empty() ||
            s2sdk::ReadFileVPK(kStyle, "GAME").empty()) return std::uint64_t{};
        failure = "could not open a private HUD entity";
        if (!g_owner) g_owner = HudRegisterOwner(Clicked, HudRetired);
        return g_owner ? OpenMenuHud(g_owner, slot, kLayout) : 0;
    }, [&](auto hud, auto& rendered) {
        failure = "could not write the page or acquire input capture";
        return !g_stopping && SessionMode(slot, menu) == mode &&
               s2sdk::GetClientMenuOffset(slot) == offset && Render(hud, menu, slot, rendered, *mode, captured);
    }, [=](auto hud) {
        if (previousMenu != menu) ClearUnusedMenuState(previousMenu);
        HudClose(hud);
    }, fallback);
}

} // namespace

std::uint64_t MenuHudNowMs() {
    return static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count());
}

void TickCustomHudMenus(std::uint64_t nowMs) {
    if (g_stopping || g_slotTimeouts.empty()) return;
    std::vector<std::pair<int, MenuHudDisplays::Display>> active;
    g_displays.ForEachDisplay([&](int slot, const MenuHudDisplays::Display& display) {
        active.emplace_back(slot, display);
    });
    for (const auto& [slot, display] : active) {
        if (!g_timeouts.contains(display.menu)) continue;
        const auto slotIt = g_slotTimeouts.find(slot);
        if (slotIt == g_slotTimeouts.end() || slotIt->second.menu != display.menu) continue;
        if (nowMs >= slotIt->second.deadlineMs) {
            g_slotTimeouts.erase(slotIt);
            Cancel(slot, display.menu, MenuCancelReason::Timeout);
            continue;
        }
        const auto remaining = static_cast<std::int32_t>((slotIt->second.deadlineMs - nowMs + 999ULL) / 1000ULL);
        if (remaining == slotIt->second.lastSeconds) continue;
        slotIt->second.lastSeconds = remaining;
        if (!OwnsSession(slot, display.menu)) continue;
        const auto* current = g_displays.Current(slot);
        if (!current || current->hud != display.hud || current->menu != display.menu) continue;
        (void)HudSetText(current->hud, "Subtitle", "subtitle",
                         FormattedSubtitle(display.menu, current->page.offset, slot));
    }
}

void ReapLostCustomHudMenus() {
    // S2SDK resolves the close callback from the current menu type, so a type
    // change can bypass ours. Retire only our layout without modifying SDK state.
    g_displays.ReapLost(OwnsSession, [](int slot, const MenuHudDisplays::Display& display) {
        g_slotTimeouts.erase(slot);
        ClearUnusedMenuState(display.menu);
        HudClose(display.hud);
    });
    // Destroying a configured menu that has never displayed emits no close callback.
    std::erase_if(g_toggles, [](const auto& entry) { return !s2sdk::IsValidMenu(entry.first); });
    std::erase_if(g_subtitles, [](const auto& entry) { return !s2sdk::IsValidMenu(entry.first); });
    std::erase_if(g_passiveHints, [](const auto& entry) { return !s2sdk::IsValidMenu(entry.first); });
    std::erase_if(g_rootClasses, [](const auto& entry) { return !s2sdk::IsValidMenu(entry.first); });
    std::erase_if(g_timeouts, [](const auto& entry) { return !s2sdk::IsValidMenu(entry.first); });
    std::erase_if(g_slotTimeouts, [](const auto& entry) { return !g_timeouts.contains(entry.second.menu); });
    TickCustomHudMenus(MenuHudNowMs());
}

bool RefreshMenuHud(int slot, std::uint32_t menu) {
    const auto* display = g_displays.Current(slot);
    if (!display || display->menu != menu) return false;
    // DisplayMenu checks ownership and retires a stale lease without touching SDK state.
    const auto previous = display->revision;
    DisplayMenu(menu, slot);
    const auto* updated = g_displays.Current(slot);
    return updated && updated->menu == menu && updated->revision > previous;
}

bool SetMenuHudCapture(int slot, std::uint32_t menu, bool captured) {
    auto* display = g_displays.Current(slot);
    if (!display || display->menu != menu || !OwnsSession(slot, menu)) return false;
    const auto hud = display->hud;
    const bool previous = display->captured;
    // Replacing capture can run another owner's close callback synchronously.
    display->captured = captured;
    if (!SetCaptureForHud(hud, captured, true)) {
        display->captured = previous;
        return false;
    }
    display = g_displays.Current(slot);
    if (!display || display->hud != hud || display->captured != captured || !OwnsSession(slot, menu)) return false;
    return RenderControls(hud, menu, display->page, display->mode, captured,
                          s2sdk::GetClientLanguageCode(slot).starts_with("zh"));
}

bool SetMenuHudToggle(std::uint32_t menu, const plg::string& label, bool checked, CustomHudMenuToggleCallback onToggle) {
    if (g_stopping || !s2sdk::IsValidMenu(menu)) return false;
    if (label.empty() || !onToggle) {
        g_toggles.erase(menu);
        return true;
    }
    if (label.find('\0') != plg::string::npos) return false;
    g_toggles.insert_or_assign(menu, FooterToggle{label, checked, onToggle, ++g_toggleRevision});
    return true;
}

bool SetMenuHudSubtitle(std::uint32_t menu, const plg::string& subtitle) {
    if (g_stopping || !s2sdk::IsValidMenu(menu)) return false;
    if (subtitle.find('\0') != plg::string::npos) return false;
    if (subtitle.empty()) g_subtitles.erase(menu);
    else g_subtitles.insert_or_assign(menu, subtitle);

    ForActiveMenuDisplays(menu, [&](int slot, const MenuHudDisplays::Display& current) {
        (void)HudSetText(current.hud, "Subtitle", "subtitle", FormattedSubtitle(menu, current.page.offset, slot));
    });
    return true;
}

bool SetMenuHudTimeout(std::uint32_t menu, std::int32_t timeoutSeconds) {
    if (g_stopping || !s2sdk::IsValidMenu(menu)) return false;
    if (timeoutSeconds <= 0) {
        g_timeouts.erase(menu);
        std::erase_if(g_slotTimeouts, [menu](const auto& entry) { return entry.second.menu == menu; });
    } else {
        g_timeouts.insert_or_assign(menu, timeoutSeconds);
        const auto deadlineMs = MenuHudNowMs() + static_cast<std::uint64_t>(timeoutSeconds) * 1000ULL;
        ForActiveMenuDisplays(menu, [&](int slot, const MenuHudDisplays::Display&) {
            g_slotTimeouts[slot] = MenuTimeoutState{menu, deadlineMs, timeoutSeconds};
        });
    }
    ForActiveMenuDisplays(menu, [&](int slot, const MenuHudDisplays::Display& current) {
        (void)HudSetText(current.hud, "Subtitle", "subtitle", FormattedSubtitle(menu, current.page.offset, slot));
    });
    return true;
}

bool SetMenuHudPassiveHint(std::uint32_t menu, const plg::string& hint) {
    if (g_stopping || !s2sdk::IsValidMenu(menu) || hint.find('\0') != plg::string::npos) return false;
    if (hint.empty()) g_passiveHints.erase(menu);
    else g_passiveHints.insert_or_assign(menu, hint);
    ForActiveMenuDisplays(menu, [&](int slot, const MenuHudDisplays::Display& current) {
        if (current.captured) return;
        const bool zh = s2sdk::GetClientLanguageCode(slot).starts_with("zh");
        (void)HudSetText(current.hud, "PassiveHint", "passive_hint", PassiveHintText(menu, zh));
    });
    return true;
}

bool SetMenuHudRootClass(std::uint32_t menu, const plg::string& className, bool enabled) {
    if (g_stopping || !s2sdk::IsValidMenu(menu) || !ValidRootClassName(className)) return false;
    const std::string key(className.data(), className.size());
    if (enabled) {
        g_rootClasses[menu].insert(key);
    } else if (const auto it = g_rootClasses.find(menu); it != g_rootClasses.end()) {
        it->second.erase(key);
        if (it->second.empty()) g_rootClasses.erase(it);
    }
    ForActiveMenuDisplays(menu, [&](int, const MenuHudDisplays::Display& current) {
        (void)HudSetClass(current.hud, "MenuRoot", className, enabled);
    });
    return true;
}

void StartCustomHudMenu() {
    g_stopping = false;
    for (auto& backend : g_backends) {
        backend.registered = s2sdk::RegisterMenuType(backend.name, DisplayMenu, CloseMenu, nullptr);
        if (backend.registered) s2sdk::PrintToServer(plg::string(std::format(
            "[Imomoe NativeBase] Registered {} menu backend", backend.name)));
    }
}

void ShutdownCustomHudMenu() {
    g_stopping = true;
    g_toggles.clear();
    g_subtitles.clear();
    g_passiveHints.clear();
    g_rootClasses.clear();
    g_timeouts.clear();
    g_slotTimeouts.clear();
    g_displays.Shutdown([](int slot, std::uint32_t menu) {
        Cancel(slot, menu, MenuCancelReason::Destroyed);
    }, HudClose);
    for (auto& backend : g_backends) {
        if (backend.registered) s2sdk::UnregisterMenuType(backend.name);
        backend.registered = false;
    }
    if (g_owner) HudUnregisterOwner(g_owner);
    g_owner = 0;
}

} // namespace funrounds::native::detail
