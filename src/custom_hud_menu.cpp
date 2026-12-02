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

MenuHudDisplays g_displays;
std::uint64_t g_owner{};
bool g_registered{};
bool g_stopping{};

bool OwnsSession(int slot, std::uint32_t menu) {
    return MenuHudOwnsSession(slot, menu, s2sdk::GetClientMenu, s2sdk::GetMenuType, s2sdk::GetDefaultMenuType);
}

void Cancel(int slot, std::uint32_t menu, MenuCancelReason reason) {
    if (OwnsSession(slot, menu)) s2sdk::CancelClientMenu(slot, reason);
}

void CloseMenu(std::uint32_t menu, int slot) {
    if (const auto hud = g_displays.Take(slot, menu)) HudClose(hud);
}

bool Render(std::uint64_t hud, std::uint32_t menu, int slot, MenuHudPage& page) {
    const bool zh = s2sdk::GetClientLanguageCode(slot).starts_with("zh");
    const int pagination = s2sdk::GetMenuPagination(menu);
    const int number = pagination > 0 ? page.offset / pagination + 1 : 1;
    const int count = s2sdk::GetMenuItemsCount(menu);
    const int pages = pagination > 0 && count > 0 ? (count - 1) / pagination + 1 : 1;
    if (!HudSetText(hud, "Title", "title", s2sdk::GetMenuTitle(menu)) ||
        !HudSetText(hud, "Subtitle", "subtitle", plg::string(std::format("{} / {}", number, pages))) ||
        !HudSetText(hud, "PreviousText", "previous", zh ? "上一页" : "Previous") ||
        !HudSetText(hud, "NextText", "next", zh ? "下一页" : "Next") ||
        !HudSetText(hud, "CloseText", "close", page.back ? (zh ? "返回" : "Back") : (zh ? "关闭" : "Close"))) {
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
    return HudSetClass(hud, "Previous", "hidden", !page.previous) &&
           HudSetClass(hud, "Next", "hidden", !page.next) &&
           HudSetClass(hud, "Close", "hidden", !(page.exit || page.back)) &&
           TryCaptureMenuHud(hud) &&
           HudSetClass(hud, "MenuRoot", "hidden", false);
}

void DisplayMenu(std::uint32_t menu, int slot);

void Clicked(std::uint64_t hud, int slot, const plg::string& button) {
    const auto* display = g_displays.Current(slot);
    if (!display || display->hud != hud) return;
    const auto menu = display->menu;
    if (!OwnsSession(slot, menu)) {
        CloseMenu(menu, slot);
        return;
    }
    if (display->page.offset != s2sdk::GetClientMenuOffset(slot)) return;
    const auto selection = display->page.Resolve(std::string_view(button.data(), button.size()));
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
    }
}

void HudRetired(std::uint64_t hud, int slot, int reason) {
    if (const auto* display = g_displays.Current(slot); display && display->hud == hud) {
        const auto menu = display->menu;
        g_displays.Take(slot, menu);
        Cancel(slot, menu, static_cast<HudCloseReason>(reason) == HudCloseReason::Replaced
            ? MenuCancelReason::Interrupted : MenuCancelReason::Destroyed);
    }
}

void DisplayMenu(std::uint32_t menu, int slot) {
    // Start or Select handlers can replace the display or change its type.
    if (!OwnsSession(slot, menu)) {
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

    g_displays.ShowPage(slot, menu, *page, [&] {
        // Verify both server-mounted resources before opening a HUD. The consumer
        // is responsible for confirming client availability before choosing this type.
        failure = "compiled menu layout or stylesheet is not mounted on the server";
        if (s2sdk::ReadFileVPK(kLayout, "GAME").empty() ||
            s2sdk::ReadFileVPK(kStyle, "GAME").empty()) return std::uint64_t{};
        failure = "could not open a private HUD entity";
        if (!g_owner) g_owner = HudRegisterOwner(Clicked, HudRetired);
        return g_owner ? HudOpen(g_owner, slot, kLayout) : 0;
    }, [&](auto hud, auto& rendered) {
        failure = "could not write the page or acquire input capture";
        return !g_stopping && OwnsSession(slot, menu) &&
               s2sdk::GetClientMenuOffset(slot) == offset && Render(hud, menu, slot, rendered);
    }, HudClose, fallback);
}

} // namespace

void ReapLostCustomHudMenus() {
    // S2SDK resolves the close callback from the current menu type, so a type
    // change can bypass ours. Retire only our layout without modifying SDK state.
    g_displays.ReapLost(OwnsSession, HudClose);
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

void StartCustomHudMenu() {
    g_stopping = false;
    g_registered = s2sdk::RegisterMenuType(kMenuHudType, DisplayMenu, CloseMenu, nullptr);
    if (g_registered) s2sdk::PrintToServer("[Imomoe NativeBase] Registered custom_hud menu backend");
}

void ShutdownCustomHudMenu() {
    g_stopping = true;
    g_displays.Shutdown([](int slot, std::uint32_t menu) {
        Cancel(slot, menu, MenuCancelReason::Destroyed);
    }, HudClose);
    if (g_registered) {
        s2sdk::UnregisterMenuType(kMenuHudType);
        g_registered = false;
    }
    if (g_owner) HudUnregisterOwner(g_owner);
    g_owner = 0;
}

} // namespace funrounds::native::detail
