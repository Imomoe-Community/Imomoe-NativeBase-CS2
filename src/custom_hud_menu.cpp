// Copyright (C) 2026 Mai Ooizumi
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "custom_hud.hpp"
#include "custom_hud_menu_page.hpp"
#include "hud_leases.hpp"

#include <format>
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

MenuHudDisplays g_displays;
std::map<std::uint32_t, FooterToggle> g_toggles;
std::map<std::uint32_t, plg::string> g_subtitles;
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
    }
}

void CloseMenu(std::uint32_t menu, int slot) {
    const auto hud = g_displays.Take(slot, menu);
    ClearUnusedMenuState(menu);
    if (hud) HudClose(hud);
}

plg::string FormattedSubtitle(std::uint32_t menu, int offset) {
    const int pagination = s2sdk::GetMenuPagination(menu);
    const int number = pagination > 0 ? offset / pagination + 1 : 1;
    const int count = s2sdk::GetMenuItemsCount(menu);
    const int pages = pagination > 0 && count > 0 ? (count - 1) / pagination + 1 : 1;
    const auto it = g_subtitles.find(menu);
    const std::string_view suffix = it != g_subtitles.end() ? std::string_view(it->second.data(), it->second.size()) : std::string_view{};
    return plg::string(FormatMenuHudSubtitle(number, pages, suffix));
}

bool RenderControls(std::uint64_t hud, std::uint32_t menu, MenuHudPage& page,
                    MenuHudMode mode, bool captured, bool zh) {
    const auto closeAction = page.CloseAction(mode);
    const auto closeText = closeAction == MenuHudAction::Back ? (zh ? "返回" : "Back") :
                           closeAction == MenuHudAction::Release ? (zh ? "收起鼠标" : "Release") :
                           (zh ? "关闭" : "Close");
    const auto toggle = g_toggles.find(menu);
    const bool showToggle = captured && toggle != g_toggles.end();
    page.footerRevision = 0;
    if (!HudSetText(hud, "CloseText", "close", closeText) ||
        !HudSetClass(hud, "MenuRoot", "passive", !captured) ||
        (!captured && !HudSetText(hud, "PassiveHint", "passive_hint", zh ? "输入 !vote 捕获鼠标投票" : "Type !vote to vote")) ||
        !HudSetClass(hud, "PassiveHint", "hidden", captured) ||
        !HudSetClass(hud, "Previous", "hidden", !captured || !page.previous) ||
        !HudSetClass(hud, "Next", "hidden", !captured || !page.next) ||
        !HudSetClass(hud, "Close", "hidden", !captured || !closeAction) ||
        (showToggle && (!HudSetText(hud, "FooterToggleText", "footer_toggle", toggle->second.label) ||
                        !HudSetClass(hud, "FooterToggle", "checked", toggle->second.checked))) ||
        !HudSetClass(hud, "FooterToggle", "hidden", !showToggle)) {
        return false;
    }
    if (showToggle) page.footerRevision = toggle->second.revision;
    return true;
}

bool Render(std::uint64_t hud, std::uint32_t menu, int slot, MenuHudPage& page, MenuHudMode mode, bool captured) {
    const bool zh = s2sdk::GetClientLanguageCode(slot).starts_with("zh");
    if (!HudSetText(hud, "Title", "title", s2sdk::GetMenuTitle(menu)) ||
        !HudSetText(hud, "Subtitle", "subtitle", FormattedSubtitle(menu, page.offset)) ||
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
        s2sdk::SetClientMenuCursor(slot, selection->item);
        if (s2sdk::SelectMenuItem(slot, selection->item)) {
            const auto* active = g_displays.Current(slot);
            if (active && active->revision == revision) DisplayMenu(menu, slot);
        }
        break;
    }
    case MenuHudAction::Previous:
        s2sdk::MenuPrevPage(slot);
        break;
    case MenuHudAction::Next:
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

void ReapLostCustomHudMenus() {
    // S2SDK resolves the close callback from the current menu type, so a type
    // change can bypass ours. Retire only our layout without modifying SDK state.
    g_displays.ReapLost(OwnsSession, [](int, const MenuHudDisplays::Display& display) {
        ClearUnusedMenuState(display.menu);
        HudClose(display.hud);
    });
    // Destroying a configured menu that has never displayed emits no close callback.
    std::erase_if(g_toggles, [](const auto& entry) { return !s2sdk::IsValidMenu(entry.first); });
    std::erase_if(g_subtitles, [](const auto& entry) { return !s2sdk::IsValidMenu(entry.first); });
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

    std::vector<std::pair<int, MenuHudDisplays::Display>> active;
    g_displays.ForEachMenu(menu, [&](int slot, const MenuHudDisplays::Display& display) {
        active.emplace_back(slot, display);
    });
    for (const auto& [slot, display] : active) {
        if (!OwnsSession(slot, menu)) continue;
        const auto* current = g_displays.Current(slot);
        if (!current || current->hud != display.hud || current->menu != menu) continue;
        (void)HudSetText(current->hud, "Subtitle", "subtitle", FormattedSubtitle(menu, current->page.offset));
    }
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
