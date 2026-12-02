// Copyright (C) 2026 Mai Ooizumi
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "custom_hud.hpp"
#include "custom_hud_menu_page.hpp"
#include "hud_leases.hpp"

#include <s2sdk/s2sdk.hpp>

#include <iostream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

using namespace funrounds::native::detail;

namespace {

constexpr int kSlot = 1;
constexpr s2sdk::MenuId kParent = 41;
constexpr s2sdk::MenuId kChild = 42;
constexpr s2sdk::MenuId kChat = 43;
using s2sdk::MenuCancelReason;
using s2sdk::MenuItemStyle;

struct Fixture {
    s2sdk::MenuDisplayCallback display{};
    s2sdk::MenuCloseCallback close{};
    void (*click)(std::uint64_t, int, const plg::string&){};
    void (*retired)(std::uint64_t, int, int){};
    s2sdk::MenuId menu{};
    s2sdk::MenuId selectOpens{};
    bool closeOnSelect{};
    int offset{};
    int parentRows{10};
    int cursor{};
    int selections{};
    int labelVersion{};
    std::uint64_t lastHud{};
    std::uint64_t hud{};
    std::uint64_t capture{};
    std::uint64_t invalidHud{};
    int captures{};
    bool allowOpen{true};
    bool styleMounted{true};
    std::map<std::pair<std::string, std::string>, std::string> text;
    std::map<std::pair<std::string, std::string>, bool> classes;
    std::vector<std::string> events;

    int Count() const { return menu == kParent ? parentRows : 1; }

    // Pinned S2SDK closes while the old ID is still active, then clears it.
    void CloseSession() {
        if (menu != kChat) close(menu, kSlot);
        menu = 0;
    }

    void Display(s2sdk::MenuId next) {
        if (menu) CloseSession();
        menu = next;
        offset = cursor = 0;
        if (menu == kChat) events.emplace_back("chat");
        else display(menu, kSlot);
    }

    bool Page(int next) {
        offset = next;
        display(menu, kSlot);
        return true;
    }
};

Fixture f;

void Check(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

void BindSdk() {
    __s2sdk_RegisterMenuType = [](const plg::string& name, auto display, auto close, auto) {
        f.display = display;
        f.close = close;
        return name == kMenuHudType;
    };
    __s2sdk_UnregisterMenuType = [](const plg::string&) { return true; };
    __s2sdk_GetClientMenu = [](int) { return f.menu; };
    __s2sdk_GetMenuType = [](s2sdk::MenuId menu) { return plg::string{menu == kChat ? "chat" : kMenuHudType}; };
    __s2sdk_GetDefaultMenuType = [] { return plg::string{"chat"}; };
    __s2sdk_GetClientLanguageCode = [](int) { return plg::string{"en"}; };
    __s2sdk_GetMenuTitle = [](s2sdk::MenuId menu) { return plg::string{menu == kParent ? "Parent" : "Child"}; };
    __s2sdk_GetMenuItemsCount = [](s2sdk::MenuId) { return f.Count(); };
    __s2sdk_GetMenuPagination = [](s2sdk::MenuId) { return kMenuHudRows; };
    __s2sdk_GetClientMenuOffset = [](int) { return f.offset; };
    __s2sdk_ClientMenuHasPrevPage = [](int) { return f.offset > 0; };
    __s2sdk_ClientMenuHasNextPage = [](int) { return f.offset + kMenuHudRows < f.Count(); };
    __s2sdk_GetMenuExitButton = [](s2sdk::MenuId) { return true; };
    __s2sdk_GetMenuExitBackButton = [](s2sdk::MenuId menu) { return menu == kChild; };
    __s2sdk_GetClientMenuCursor = [](int) { return f.cursor; };
    __s2sdk_SetClientMenuCursor = [](int, int item) { f.cursor = item; };
    __s2sdk_GetMenuItemStyle = [](s2sdk::MenuId menu, int item) {
        if (menu == kParent && item == 5) return MenuItemStyle::Disabled;
        if (menu == kParent && item == 6) return MenuItemStyle::Spacer;
        return MenuItemStyle::Default;
    };
    __s2sdk_GetMenuItemDisplay = [](s2sdk::MenuId, int item) {
        return plg::string(std::to_string(item) + ":" + std::to_string(f.labelVersion));
    };
    __s2sdk_IsMenuItemSelectable = [](s2sdk::MenuId menu, int item) {
        return s2sdk::GetMenuItemStyle(menu, item) == MenuItemStyle::Default;
    };
    __s2sdk_SelectMenuItem = [](int, int) {
        if (f.closeOnSelect) f.CloseSession();
        ++f.selections;
        ++f.labelVersion;
        if (f.selectOpens) f.Display(f.selectOpens);
        return true;
    };
    __s2sdk_MenuPrevPage = [](int) { return f.Page(f.offset - kMenuHudRows); };
    __s2sdk_MenuNextPage = [](int) { return f.Page(f.offset + kMenuHudRows); };
    __s2sdk_CancelClientMenu = [](int, MenuCancelReason reason) {
        const bool exit = reason == MenuCancelReason::Exit;
        Check(exit || reason == MenuCancelReason::Interrupted, "unexpected SDK menu cancel reason");
        f.events.emplace_back(exit ? "exit" : "cancel");
        f.CloseSession();
        if (exit) f.Display(kChat); // The old menu's Cancel handler opens a chat menu.
        return true;
    };
    __s2sdk_ReadFileVPK = [](const plg::string& path, const plg::string& pathId) {
        Check(pathId == "GAME", "fresh HUD must check the server mount");
        const bool layout = path.ends_with(".vxml_c");
        f.events.emplace_back(layout ? "layout" : "style");
        return plg::string{layout || f.styleMounted ? "mounted" : ""};
    };
    __s2sdk_PrintToServer = [](const plg::string&) {};
}

void RefreshAndPage() {
    f.Display(kParent);
    const auto hud = f.hud;
    Check(hud && f.capture == hud && f.captures == 1, "first display must open and capture");
    f.events.clear();
    f.cursor = 7;
    ++f.labelVersion;
    Check(RefreshMenuHud(kSlot, kParent) && f.hud == hud && f.capture == hud && f.captures == 1 &&
          f.events.empty() && f.text.at({"ItemText8", "item_8"}) == "7:1",
          "same-menu refresh must report success without reopening, reacquiring or probing mounts");
    Check(f.classes.at({"Item6", "disabled"}) && f.classes.at({"Item7", "spacer"}) &&
          f.classes.at({"Item8", "selected"}), "full page must seed row state");

    f.parentRows = 5;
    Check(RefreshMenuHud(kSlot, kParent) && f.hud == hud && f.capture == hud && f.events.empty(),
          "shrinking the same page must reuse the HUD");
    for (int row = 6; row <= kMenuHudRows; ++row) {
        const auto number = std::to_string(row);
        const auto panel = "Item" + number;
        Check(f.text.at({"ItemText" + number, "item_" + number}).empty() &&
              f.classes.at({panel, "hidden"}) && !f.classes.at({panel, "disabled"}) &&
              !f.classes.at({panel, "spacer"}) && !f.classes.at({panel, "selected"}),
              "short page must clear and hide every unused row");
    }
    f.click(hud, kSlot, "Item6");
    Check(f.selections == 0, "hidden rows must not dispatch a selection");
    f.click(hud, kSlot, "Item2");
    Check(f.selections == 1 && f.cursor == 1 && f.text.at({"ItemText2", "item_2"}) == "1:2" &&
          f.classes.at({"Item2", "selected"}) && f.hud == hud && f.events.empty() && f.captures == 1,
          "a stay-open selection must redraw in place");

    f.parentRows = 10;
    Check(RefreshMenuHud(kSlot, kParent) && !f.classes.at({"Item8", "hidden"}) && f.events.empty(),
          "growing the same page must reveal its rows again");
    f.click(hud, kSlot, "Next");
    const auto nextHud = f.hud;
    Check(nextHud && nextHud != hud && f.capture == nextHud &&
          f.events == std::vector<std::string>{"close", "layout", "style", "open"} &&
          f.text.at({"ItemText1", "item_1"}) == "8:2", "a page turn must open a fresh HUD");
    f.click(hud, kSlot, "Item1");
    Check(f.selections == 1 && f.cursor == 1, "a late click from the old page must not select row 1");
    f.click(nextHud, kSlot, "Item1");
    Check(f.selections == 2 && f.cursor == 8 && f.hud == nextHud, "row 1 must work on the new page");
    f.events.clear();
    f.click(nextHud, kSlot, "Previous");
    Check(f.hud && f.hud != nextHud && f.offset == 0 &&
          f.events == std::vector<std::string>{"close", "layout", "style", "open"},
          "turning back must also open a fresh HUD");
}

void Submenu() {
    const auto hud = f.hud;
    f.events.clear();
    f.Display(kChild);
    const auto childHud = f.hud;
    f.close(kParent, kSlot); // A stale close must not affect the new owner.
    ReapLostCustomHudMenus();
    Check(childHud && childHud != hud && f.hud == childHud && f.capture == childHud &&
          f.events == std::vector<std::string>{"close", "layout", "style", "open"} &&
          f.text.at({"Title", "title"}) == "Child" && !RefreshMenuHud(kSlot, kParent),
          "a submenu needs a new HUD that a stale close cannot retire");
    const int selections = f.selections;
    f.click(hud, kSlot, "Item1");
    Check(f.selections == selections && f.menu == kChild, "a late parent click must not select a child item");

    f.events.clear();
    f.closeOnSelect = true;
    f.selectOpens = kParent;
    f.click(childHud, kSlot, "Item1");
    Check(f.hud && f.hud != childHud && f.capture == f.hud && f.selections == selections + 1 &&
          f.events == std::vector<std::string>{"close", "layout", "style", "open"} &&
          f.text.at({"Title", "title"}) == "Parent", "close-on-select must open a fresh HUD for a submenu");
}

void FailedReuse() {
    f.events.clear();
    const auto stale = f.hud;
    f.invalidHud = stale;
    Check(RefreshMenuHud(kSlot, kParent) && f.hud != stale && f.capture == f.hud &&
          f.events == std::vector<std::string>{"close", "layout", "style", "open"},
          "an invalid HUD must retire before checking mounts and opening a replacement");

    f.events.clear();
    f.invalidHud = f.hud;
    f.allowOpen = false;
    Check(!RefreshMenuHud(kSlot, kParent) && !f.hud && !f.capture && !f.menu &&
          f.events == std::vector<std::string>{"close", "layout", "style", "open", "cancel"},
          "an unsuccessful reopen must cancel with no HUD or capture remaining");

    f.events.clear();
    f.styleMounted = false;
    f.Display(kParent);
    Check(!f.menu && f.events == std::vector<std::string>{"layout", "style", "cancel"},
          "a missing stylesheet must stop a fresh open");
}

void ExitToChat() {
    f.allowOpen = f.styleMounted = true;
    f.Display(kParent);
    const auto hud = f.hud;
    f.events.clear();
    f.click(hud, kSlot, "Close");
    Check(f.menu == kChat && !f.hud && !f.capture &&
          f.events == std::vector<std::string>{"exit", "close", "chat"},
          "exit must release capture before the replacement chat menu displays");
    f.click(hud, kSlot, "Item1");
    ReapLostCustomHudMenus();
    Check(f.menu == kChat && !RefreshMenuHud(kSlot, kParent) &&
          f.events == std::vector<std::string>{"exit", "close", "chat"},
          "a late click or frame reap must not cancel chat or release capture again");
}

} // namespace

extern "C" std::uint64_t HudRegisterOwner(decltype(f.click) click, decltype(f.retired) retired) {
    f.click = click;
    f.retired = retired;
    return 1;
}

extern "C" void HudUnregisterOwner(std::uint64_t) {}

extern "C" std::uint64_t HudOpen(std::uint64_t, int, const plg::string&) {
    f.events.emplace_back("open");
    if (!f.allowOpen) return 0;
    f.text.clear();
    f.classes.clear();
    return f.hud = ++f.lastHud;
}

extern "C" void HudClose(std::uint64_t hud) {
    Check(hud && hud == f.hud, "must close the owned HUD");
    f.events.emplace_back("close");
    f.hud = f.capture = 0;
    f.retired(hud, kSlot, static_cast<int>(HudCloseReason::Explicit));
}

extern "C" bool HudSetText(std::uint64_t hud, const plg::string& panel, const plg::string& variable,
                           const plg::string& value) {
    if (hud != f.hud || hud == f.invalidHud) return false;
    f.text[{panel.c_str(), variable.c_str()}] = value.c_str();
    return true;
}

extern "C" bool HudSetClass(std::uint64_t hud, const plg::string& panel, const plg::string& name, bool enabled) {
    if (hud != f.hud || hud == f.invalidHud) return false;
    f.classes[{panel.c_str(), name.c_str()}] = enabled;
    return true;
}

bool funrounds::native::detail::TryCaptureMenuHud(std::uint64_t hud) {
    if (hud != f.hud) return false;
    if (f.capture != hud) {
        f.capture = hud;
        ++f.captures;
    }
    return true;
}

int main() {
    try {
        BindSdk();
        StartCustomHudMenu();
        RefreshAndPage();
        Submenu();
        FailedReuse();
        ExitToChat();
        ShutdownCustomHudMenu();
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
