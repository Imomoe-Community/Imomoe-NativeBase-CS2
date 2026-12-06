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
constexpr int kSecondSlot = 2;
constexpr s2sdk::MenuId kParent = 41;
constexpr s2sdk::MenuId kChild = 42;
constexpr s2sdk::MenuId kChat = 43;
constexpr s2sdk::MenuId kVote = 44;
constexpr s2sdk::MenuId kNeverDisplayed = 45;
using s2sdk::MenuCancelReason;
using s2sdk::MenuItemStyle;

struct Fixture {
    struct Backend {
        s2sdk::MenuDisplayCallback display;
        s2sdk::MenuCloseCallback close;
    };
    struct Client {
        s2sdk::MenuId menu{};
        int offset{};
        int cursor{};
        std::uint64_t hud{};
        std::uint64_t capture{};
        std::map<std::pair<std::string, std::string>, std::string> text;
        std::map<std::pair<std::string, std::string>, bool> classes;
    };
    std::array<Client, 2> clients;
    std::map<std::string, Backend> backends;
    void (*click)(std::uint64_t, int, const plg::string&){};
    void (*retired)(std::uint64_t, int, int){};
    s2sdk::MenuId selectOpens{};
    bool closeOnSelect{};
    bool zh{};
    bool pendingValid{true};
    const char* parentType{kMenuHudType};
    bool voteHasBack{};
    int parentRows{10};
    int selections{};
    int labelVersion{};
    std::uint64_t lastHud{};
    std::uint64_t invalidHud{};
    int captures{};
    bool allowOpen{true};
    bool styleMounted{true};
    std::vector<std::string> events;

    int Count(s2sdk::MenuId menu) const { return menu == kParent || menu == kVote ? parentRows : 1; }

    Client& ForSlot(int slot) { return clients.at(static_cast<std::size_t>(slot - kSlot)); }

    std::optional<int> SlotForHud(std::uint64_t hud) {
        for (int slot : {kSlot, kSecondSlot}) {
            if (hud && ForSlot(slot).hud == hud) return slot;
        }
        return std::nullopt;
    }

    const char* Type(s2sdk::MenuId id) const {
        if (id == kParent) return parentType;
        if (id == kChat) return "chat";
        return id == kVote ? kMenuHudPassiveType : kMenuHudType;
    }

    // Pinned S2SDK closes while the old ID is still active, then clears it.
    void CloseSession(int slot = kSlot) {
        auto& client = ForSlot(slot);
        if (const auto it = backends.find(Type(client.menu)); it != backends.end()) it->second.close(client.menu, slot);
        client.menu = 0;
    }

    void Display(s2sdk::MenuId next, int slot = kSlot) {
        auto& client = ForSlot(slot);
        if (client.menu) CloseSession(slot);
        client.menu = next;
        client.offset = client.cursor = 0;
        if (const auto it = backends.find(Type(next)); it != backends.end()) it->second.display(next, slot);
        else events.emplace_back("chat");
    }

    bool Page(int slot, int next) {
        auto& client = ForSlot(slot);
        client.offset = next;
        backends.at(Type(client.menu)).display(client.menu, slot);
        return true;
    }
};

Fixture f;
auto& first = f.ForSlot(kSlot);

void Check(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

void BindSdk() {
    __s2sdk_RegisterMenuType = [](const plg::string& name, auto display, auto close, auto) {
        return f.backends.emplace(name.c_str(), Fixture::Backend{display, close}).second;
    };
    __s2sdk_UnregisterMenuType = [](const plg::string& name) { return f.backends.erase(name.c_str()) != 0; };
    __s2sdk_GetClientMenu = [](int slot) { return f.ForSlot(slot).menu; };
    __s2sdk_GetMenuType = [](s2sdk::MenuId menu) { return plg::string{f.Type(menu)}; };
    __s2sdk_IsValidMenu = [](s2sdk::MenuId menu) {
        return (menu >= kParent && menu <= kVote) || (menu == kNeverDisplayed && f.pendingValid);
    };
    __s2sdk_GetDefaultMenuType = [] { return plg::string{"chat"}; };
    __s2sdk_GetClientLanguageCode = [](int) { return plg::string{f.zh ? "zh-CN" : "en"}; };
    __s2sdk_GetMenuTitle = [](s2sdk::MenuId menu) { return plg::string{menu == kParent ? "Parent" : "Child"}; };
    __s2sdk_GetMenuItemsCount = [](s2sdk::MenuId menu) { return f.Count(menu); };
    __s2sdk_GetMenuPagination = [](s2sdk::MenuId) { return kMenuHudRows; };
    __s2sdk_GetClientMenuOffset = [](int slot) { return f.ForSlot(slot).offset; };
    __s2sdk_ClientMenuHasPrevPage = [](int slot) { return f.ForSlot(slot).offset > 0; };
    __s2sdk_ClientMenuHasNextPage = [](int slot) {
        const auto& client = f.ForSlot(slot);
        return client.offset + kMenuHudRows < f.Count(client.menu);
    };
    __s2sdk_GetMenuExitButton = [](s2sdk::MenuId menu) { return menu != kVote; };
    __s2sdk_GetMenuExitBackButton = [](s2sdk::MenuId menu) { return menu == kChild || (menu == kVote && f.voteHasBack); };
    __s2sdk_GetClientMenuCursor = [](int slot) { return f.ForSlot(slot).cursor; };
    __s2sdk_SetClientMenuCursor = [](int slot, int item) { f.ForSlot(slot).cursor = item; };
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
    __s2sdk_SelectMenuItem = [](int slot, int) {
        if (f.closeOnSelect) f.CloseSession(slot);
        ++f.selections;
        ++f.labelVersion;
        if (f.selectOpens) f.Display(f.selectOpens, slot);
        return true;
    };
    __s2sdk_MenuPrevPage = [](int slot) { return f.Page(slot, f.ForSlot(slot).offset - kMenuHudRows); };
    __s2sdk_MenuNextPage = [](int slot) { return f.Page(slot, f.ForSlot(slot).offset + kMenuHudRows); };
    __s2sdk_CancelClientMenu = [](int slot, MenuCancelReason reason) {
        const bool exit = reason == MenuCancelReason::Exit;
        const bool back = reason == MenuCancelReason::ExitBack;
        const bool timeout = reason == MenuCancelReason::Timeout;
        Check(exit || back || timeout || reason == MenuCancelReason::Interrupted || reason == MenuCancelReason::Destroyed,
              "unexpected SDK menu cancel reason");
        f.events.emplace_back(exit ? "exit" : back ? "back" : timeout ? "timeout" : "cancel");
        f.CloseSession(slot);
        if (exit) f.Display(kChat, slot); // The old menu's Cancel handler opens a chat menu.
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
    const auto hud = first.hud;
    Check(hud && first.capture == hud && f.captures == 1, "first display must open and capture");
    f.events.clear();
    first.cursor = 7;
    ++f.labelVersion;
    Check(RefreshMenuHud(kSlot, kParent) && first.hud == hud && first.capture == hud && f.captures == 1 &&
          f.events.empty() && first.text.at({"ItemText8", "item_8"}) == "7:1",
          "same-menu refresh must report success without reopening, reacquiring or probing mounts");
    Check(first.classes.at({"Item6", "disabled"}) && first.classes.at({"Item7", "spacer"}) &&
          first.classes.at({"Item8", "selected"}), "full page must seed row state");

    f.parentRows = 5;
    Check(RefreshMenuHud(kSlot, kParent) && first.hud == hud && first.capture == hud && f.events.empty(),
          "shrinking the same page must reuse the HUD");
    for (int row = 6; row <= kMenuHudRows; ++row) {
        const auto number = std::to_string(row);
        const auto panel = "Item" + number;
        Check(first.text.at({"ItemText" + number, "item_" + number}).empty() &&
              first.classes.at({panel, "hidden"}) && !first.classes.at({panel, "disabled"}) &&
              !first.classes.at({panel, "spacer"}) && !first.classes.at({panel, "selected"}),
              "short page must clear and hide every unused row");
    }
    f.click(hud, kSlot, "Item6");
    Check(f.selections == 0, "hidden rows must not dispatch a selection");
    f.click(hud, kSlot, "Item2");
    Check(f.selections == 1 && first.cursor == 1 && first.text.at({"ItemText2", "item_2"}) == "1:2" &&
          first.classes.at({"Item2", "selected"}) && first.hud == hud && f.events.empty() && f.captures == 1,
          "a stay-open selection must redraw in place");

    f.parentRows = 10;
    Check(RefreshMenuHud(kSlot, kParent) && !first.classes.at({"Item8", "hidden"}) && f.events.empty(),
          "growing the same page must reveal its rows again");
    f.click(hud, kSlot, "Next");
    const auto nextHud = first.hud;
    Check(nextHud && nextHud != hud && first.capture == nextHud &&
          f.events == std::vector<std::string>{"close", "layout", "style", "open"} &&
          first.text.at({"ItemText1", "item_1"}) == "8:2", "a page turn must open a fresh HUD");
    f.click(hud, kSlot, "Item1");
    Check(f.selections == 1 && first.cursor == 1, "a late click from the old page must not select row 1");
    f.click(nextHud, kSlot, "Item1");
    Check(f.selections == 2 && first.cursor == 8 && first.hud == nextHud, "row 1 must work on the new page");
    f.events.clear();
    f.click(nextHud, kSlot, "Previous");
    Check(first.hud && first.hud != nextHud && first.offset == 0 &&
          f.events == std::vector<std::string>{"close", "layout", "style", "open"},
          "turning back must also open a fresh HUD");
}

void Submenu() {
    const auto hud = first.hud;
    f.events.clear();
    f.Display(kChild);
    const auto childHud = first.hud;
    f.backends.at(kMenuHudType).close(kParent, kSlot); // A stale close must not affect the new owner.
    ReapLostCustomHudMenus();
    Check(childHud && childHud != hud && first.hud == childHud && first.capture == childHud &&
          f.events == std::vector<std::string>{"close", "layout", "style", "open"} &&
          first.text.at({"Title", "title"}) == "Child" && !RefreshMenuHud(kSlot, kParent),
          "a submenu needs a new HUD that a stale close cannot retire");
    const int selections = f.selections;
    f.click(hud, kSlot, "Item1");
    Check(f.selections == selections && first.menu == kChild, "a late parent click must not select a child item");

    f.events.clear();
    f.closeOnSelect = true;
    f.selectOpens = kParent;
    f.click(childHud, kSlot, "Item1");
    Check(first.hud && first.hud != childHud && first.capture == first.hud && f.selections == selections + 1 &&
          f.events == std::vector<std::string>{"close", "layout", "style", "open"} &&
          first.text.at({"Title", "title"}) == "Parent", "close-on-select must open a fresh HUD for a submenu");
}

void FailedReuse() {
    f.events.clear();
    const auto stale = first.hud;
    f.invalidHud = stale;
    Check(RefreshMenuHud(kSlot, kParent) && first.hud != stale && first.capture == first.hud &&
          f.events == std::vector<std::string>{"close", "layout", "style", "open"},
          "an invalid HUD must retire before checking mounts and opening a replacement");

    f.events.clear();
    f.invalidHud = first.hud;
    f.allowOpen = false;
    Check(!RefreshMenuHud(kSlot, kParent) && !first.hud && !first.capture && !first.menu &&
          f.events == std::vector<std::string>{"close", "layout", "style", "open", "cancel"},
          "an unsuccessful reopen must cancel with no HUD or capture remaining");

    f.events.clear();
    f.styleMounted = false;
    f.Display(kParent);
    Check(!first.menu && f.events == std::vector<std::string>{"layout", "style", "cancel"},
          "a missing stylesheet must stop a fresh open");
}

void ExitToChat() {
    f.allowOpen = f.styleMounted = true;
    f.Display(kParent);
    const auto hud = first.hud;
    f.events.clear();
    f.click(hud, kSlot, "Close");
    Check(first.menu == kChat && !first.hud && !first.capture &&
          f.events == std::vector<std::string>{"exit", "close", "chat"},
          "exit must release capture before the replacement chat menu displays");
    f.click(hud, kSlot, "Item1");
    ReapLostCustomHudMenus();
    Check(first.menu == kChat && !RefreshMenuHud(kSlot, kParent) &&
          f.events == std::vector<std::string>{"exit", "close", "chat"},
          "a late click or frame reap must not cancel chat or release capture again");
}

void PassiveCapture() {
    f.closeOnSelect = false;
    f.selectOpens = 0;
    first.capture = 999; // Another NativeBase layout already has input capture.
    f.Display(kVote);
    const auto hud = first.hud;
    const auto captures = f.captures;
    const auto selections = f.selections;
    f.events.clear();
    Check(hud && first.capture == 999 && first.classes.at({"MenuRoot", "passive"}) &&
          !first.classes.at({"PassiveHint", "hidden"}) && first.classes.at({"FooterToggle", "hidden"}) &&
          first.text.at({"PassiveHint", "passive_hint"}) == "Type !vote to vote" &&
          first.classes.at({"Next", "hidden"}) && first.classes.at({"Close", "hidden"}),
          "a passive vote must be visible without taking capture or exposing controls");
    f.click(hud, kSlot, "Item1");
    f.click(hud, kSlot, "Next");
    f.click(hud, kSlot, "Close");
    Check(f.selections == selections && first.offset == 0 && first.menu == kVote &&
          !SetMenuHudCapture(kSlot, kParent, true) &&
          RefreshMenuHud(kSlot, kVote) && first.hud == hud && first.capture == 999 && f.events.empty(),
          "uncaptured clicks and mismatched requests must be ignored; refresh must preserve passive display");

    Check(SetMenuHudCapture(kSlot, kVote, true) && first.hud == hud && first.capture == hud &&
          f.captures == captures + 1 && f.events.empty() && !first.classes.at({"MenuRoot", "passive"}) &&
          first.classes.at({"PassiveHint", "hidden"}) && !first.classes.at({"Next", "hidden"}) &&
          !first.classes.at({"Close", "hidden"}) && first.text.at({"CloseText", "close"}) == "Release",
          "explicit capture must reveal Release in place even with the SDK exit button disabled");
    Check(RefreshMenuHud(kSlot, kVote) && first.hud == hud && first.capture == hud && f.captures == captures + 1,
          "same-page refresh must preserve an active passive-menu capture");
    f.click(hud, kSlot, "Next");
    const auto next = first.hud;
    Check(next != hud && first.capture == next && first.offset == 8 && !first.classes.at({"Previous", "hidden"}),
          "a captured vote must keep capture through a page turn");
    f.events.clear();
    f.zh = true;
    f.click(next, kSlot, "Close");
    Check(first.menu == kVote && first.hud == next && !first.capture && f.events.empty() &&
          first.classes.at({"Previous", "hidden"}) && first.classes.at({"Close", "hidden"}) &&
          first.text.at({"PassiveHint", "passive_hint"}) == "输入 !vote 捕获鼠标投票",
          "Close on a captured vote must release the cursor and keep the S2SDK menu and page");
    first.capture = 999;
    Check(RefreshMenuHud(kSlot, kVote) && first.capture == 999 && first.hud == next && f.events.empty(),
          "an uncaptured vote survives capture by a different layout");
    Check(SetMenuHudCapture(kSlot, kVote, true) && first.text.at({"CloseText", "close"}) == "收起鼠标",
          "the vote must be recapturable with the localized release action");
    f.closeOnSelect = true;
    f.click(next, kSlot, "Item1");
    Check(f.selections == selections + 1 && !first.menu && !first.hud && !first.capture,
          "selecting an item must keep the SDK's close-on-select behavior");

    f.zh = false;
    f.Display(kVote);
    const auto stolen = first.hud;
    Check(SetMenuHudCapture(kSlot, kVote, true), "vote must capture again");
    f.events.clear();
    first.hud = 0; // The lease layer has retired the previous capture holder.
    first.capture = 999;
    f.retired(stolen, kSlot, static_cast<int>(HudCloseReason::Replaced));
    Check(!first.menu && first.capture == 999 && f.events == std::vector<std::string>{"cancel"},
          "replacing a captured vote must cancel its SDK session without touching the new capture holder");
    first.capture = 0;

    f.voteHasBack = true;
    f.Display(kVote);
    Check(SetMenuHudCapture(kSlot, kVote, true) && !first.classes.at({"Back", "hidden"}) &&
          first.text.at({"BackText", "back"}) == "Back" && !first.classes.at({"Close", "hidden"}) &&
          first.text.at({"CloseText", "close"}) == "Release",
          "captured passive menu with Back must expose separate Back and Release buttons");
    f.events.clear();
    f.click(first.hud, kSlot, "Close");
    Check(first.menu == kVote && !first.capture && f.events.empty(),
          "Close on passive menu with Back must still release capture without cancelling");
    Check(SetMenuHudCapture(kSlot, kVote, true), "vote must capture again for Back click");
    f.click(first.hud, kSlot, "Back");
    Check(!first.menu && !first.capture && f.events == std::vector<std::string>{"back", "close"},
          "Back must end the SDK session with ExitBack");
    f.voteHasBack = false;
}

int toggleCalls{};

void Toggle(int slot, s2sdk::MenuId menu) {
    Check(slot == kSlot && menu == kParent, "footer callback must receive its slot and SDK menu ID");
    ++toggleCalls;
    Check(SetMenuHudToggle(menu, "Keep open", true, Toggle) && RefreshMenuHud(slot, menu),
          "footer callback must be able to update its own configuration and refresh");
}

void Footer() {
    Check(!SetMenuHudToggle(0, "Invalid", false, Toggle) &&
          SetMenuHudToggle(kParent, "Keep open", false, Toggle), "configure a valid menu before display");
    f.Display(kParent);
    const auto hud = first.hud;
    f.events.clear();
    Check(hud && !first.classes.at({"FooterToggle", "hidden"}) && !first.classes.at({"FooterToggle", "checked"}) &&
          first.text.at({"FooterToggleText", "footer_toggle"}) == "Keep open", "draw an unchecked footer");
    f.click(hud, kSlot, "FooterToggle");
    Check(toggleCalls == 1 && first.hud == hud && first.capture == hud && f.events.empty() &&
          first.classes.at({"FooterToggle", "checked"}), "activate and redraw the checked footer in place");
    Check(SetMenuHudCapture(kSlot, kParent, false) && first.classes.at({"FooterToggle", "hidden"}),
          "releasing an interactive menu must also hide the footer");
    f.click(hud, kSlot, "FooterToggle");
    Check(toggleCalls == 1 && SetMenuHudCapture(kSlot, kParent, true) &&
          !first.classes.at({"FooterToggle", "hidden"}) && first.classes.at({"FooterToggle", "checked"}),
          "ignore uncaptured footer clicks and restore the same checked state on capture");
    Check(SetMenuHudToggle(kParent, "", false, Toggle) && RefreshMenuHud(kSlot, kParent) &&
          first.classes.at({"FooterToggle", "hidden"}) && first.hud == hud && f.events.empty(),
          "clearing the footer must hide it without replacing the HUD");
    f.click(hud, kSlot, "FooterToggle");
    Check(toggleCalls == 1, "a cleared callback must never run");

    Check(SetMenuHudToggle(kParent, "Keep open", false, Toggle), "reconfigure the footer");
    f.CloseSession();
    f.Display(kParent);
    Check(first.classes.at({"FooterToggle", "hidden"}), "closing the last display must forget the footer");

    Check(SetMenuHudToggle(kParent, "Keep open", false, Toggle), "configure another active footer");
    f.parentType = "chat"; // Close callback is now resolved through another backend.
    ReapLostCustomHudMenus();
    Check(!first.hud, "reap the abandoned display");
    f.parentType = kMenuHudType;
    f.Display(kParent);
    Check(first.classes.at({"FooterToggle", "hidden"}), "reaping a lost session must also forget its footer");
    f.CloseSession();

    Check(SetMenuHudToggle(kNeverDisplayed, "Never shown", true, Toggle), "configure a pending footer");
    f.pendingValid = false;
    ReapLostCustomHudMenus();
    f.pendingValid = true;
    f.Display(kNeverDisplayed);
    Check(first.classes.at({"FooterToggle", "hidden"}), "prune a menu destroyed before its first display");
    f.CloseSession();
}

void SharedFooterRequiresRefresh() {
    auto& second = f.ForSlot(kSecondSlot);
    f.Display(kParent);
    f.Display(kParent, kSecondSlot);
    const auto secondHud = second.hud;
    static std::vector<int> callbacks;
    const auto onToggle = +[](int slot, s2sdk::MenuId menu) {
        Check(menu == kParent, "shared footer must dispatch the configured menu ID");
        callbacks.push_back(slot);
    };

    Check(secondHud && second.capture == secondHud && second.classes.at({"FooterToggle", "hidden"}) &&
          SetMenuHudToggle(kParent, "Keep open", false, onToggle) && RefreshMenuHud(kSlot, kParent),
          "only the refreshed slot should receive the new footer");
    f.click(secondHud, kSecondSlot, "FooterToggle");
    Check(callbacks.empty(), "a captured slot must not dispatch a footer it has never rendered");
    Check(RefreshMenuHud(kSecondSlot, kParent) && second.hud == secondHud &&
          !second.classes.at({"FooterToggle", "hidden"}), "refresh must render the new footer in place");
    f.click(secondHud, kSecondSlot, "FooterToggle");
    Check(callbacks == std::vector<int>{kSecondSlot}, "the refreshed slot can activate the footer");

    Check(SetMenuHudToggle(kParent, "Keep open", true, onToggle) && RefreshMenuHud(kSlot, kParent) &&
          first.classes.at({"FooterToggle", "checked"}) && !second.classes.at({"FooterToggle", "checked"}),
          "changing the footer with the same callback must still create a new rendered state");
    f.click(secondHud, kSecondSlot, "FooterToggle");
    Check(callbacks == std::vector<int>{kSecondSlot}, "stale footer state must not dispatch");
    f.click(first.hud, kSlot, "FooterToggle");
    Check(RefreshMenuHud(kSecondSlot, kParent) && second.hud == secondHud, "catch up the second view in place");
    f.click(secondHud, kSecondSlot, "FooterToggle");
    Check(callbacks == std::vector<int>{kSecondSlot, kSlot, kSecondSlot}, "both refreshed slots can dispatch");
    f.CloseSession(kSecondSlot);
    f.CloseSession();
}

void RegistrationCollision() {
    f.backends.emplace(kMenuHudPassiveType, Fixture::Backend{
        [](s2sdk::MenuId, int) { f.events.emplace_back("foreign display"); },
        [](s2sdk::MenuId, int) { f.events.emplace_back("foreign close"); },
    });
    StartCustomHudMenu();
    f.Display(kParent);
    f.Display(kParent, kSecondSlot);
    auto& second = f.ForSlot(kSecondSlot);
    Check(first.capture && second.capture, "the non-colliding type must still open NativeBase displays");

    f.parentType = kMenuHudPassiveType;
    f.Display(kParent);
    f.Display(kParent, kSecondSlot);
    Check(f.events.back() == "foreign display" && first.hud && second.hud,
          "same-ID redisplay through the foreign type bypasses NativeBase's close callback");
    f.events.clear();
    Check(!SetMenuHudCapture(kSlot, kParent, false) && !RefreshMenuHud(kSlot, kParent) &&
          !first.hud && first.menu == kParent, "stale requests must not claim the foreign session");
    ShutdownCustomHudMenu();
    Check(!second.hud && second.menu == kParent && f.backends.contains(kMenuHudPassiveType) &&
          !f.backends.contains(kMenuHudType) && f.events == std::vector<std::string>{"close", "close"},
          "shutdown must retire only NativeBase HUDs without cancelling the foreign sessions");
}

} // namespace

extern "C" std::uint64_t HudRegisterOwner(decltype(f.click) click, decltype(f.retired) retired) {
    f.click = click;
    f.retired = retired;
    return 1;
}

extern "C" void HudUnregisterOwner(std::uint64_t) {}

std::uint64_t funrounds::native::detail::OpenMenuHud(std::uint64_t, int slot, const plg::string&) {
    f.events.emplace_back("open");
    if (!f.allowOpen) return 0;
    auto& client = f.ForSlot(slot);
    client.text.clear();
    client.classes.clear();
    return client.hud = ++f.lastHud;
}

extern "C" void HudClose(std::uint64_t hud) {
    const auto slot = f.SlotForHud(hud);
    Check(slot.has_value(), "must close the owned HUD");
    auto& client = f.ForSlot(*slot);
    f.events.emplace_back("close");
    client.hud = 0;
    if (client.capture == hud) client.capture = 0;
    f.retired(hud, *slot, static_cast<int>(HudCloseReason::Explicit));
}

extern "C" bool HudSetText(std::uint64_t hud, const plg::string& panel, const plg::string& variable,
                           const plg::string& value) {
    const auto slot = f.SlotForHud(hud);
    if (!slot || hud == f.invalidHud) return false;
    f.ForSlot(*slot).text[{panel.c_str(), variable.c_str()}] = value.c_str();
    return true;
}

extern "C" bool HudSetClass(std::uint64_t hud, const plg::string& panel, const plg::string& name, bool enabled) {
    const auto slot = f.SlotForHud(hud);
    if (!slot || hud == f.invalidHud) return false;
    f.ForSlot(*slot).classes[{panel.c_str(), name.c_str()}] = enabled;
    return true;
}

bool funrounds::native::detail::SetCaptureForHud(std::uint64_t hud, bool captured, bool replace) {
    const auto slot = f.SlotForHud(hud);
    if (!slot || hud == f.invalidHud) return false;
    auto& client = f.ForSlot(*slot);
    if (!captured) {
        if (client.capture == hud) client.capture = 0;
    } else if (client.capture != hud) {
        if (client.capture && !replace) return false;
        client.capture = hud;
        ++f.captures;
    }
    return true;
}

void SubtitleSuffix() {
    Check(!SetMenuHudSubtitle(0, "20s") && !SetMenuHudSubtitle(kParent, plg::string("2\0s", 3)) &&
          SetMenuHudSubtitle(kParent, "29s"), "valid menu must accept subtitle suffix before display");
    f.parentRows = 10;
    f.Display(kParent);
    const auto hud = first.hud;
    const auto captures = f.captures;
    Check(first.text.at({"Subtitle", "subtitle"}) == "1 / 2 \xC2\xB7 29s",
          "initial render must include configured subtitle suffix");
    Check(SetMenuHudSubtitle(kParent, "28s") && first.hud == hud && f.captures == captures &&
          first.text.at({"Subtitle", "subtitle"}) == "1 / 2 \xC2\xB7 28s",
          "live subtitle update must not recreate or re-capture the HUD");
    f.click(hud, kSlot, "Next");
    Check(first.text.at({"Subtitle", "subtitle"}) == "2 / 2 \xC2\xB7 28s",
          "page navigation must preserve the subtitle suffix");
    Check(SetMenuHudSubtitle(kParent, "") &&
          first.text.at({"Subtitle", "subtitle"}) == "2 / 2",
          "empty subtitle must clear the suffix in place");
    Check(SetMenuHudSubtitle(kParent, "15s"), "set suffix before closing");
    f.CloseSession();
    f.Display(kParent);
    Check(first.text.at({"Subtitle", "subtitle"}) == "1 / 2",
          "closing the last display must forget the subtitle suffix");
    Check(SetMenuHudSubtitle(kNeverDisplayed, "9s"), "set pending suffix");
    f.pendingValid = false;
    ReapLostCustomHudMenus();
    f.pendingValid = true;
    f.Display(kNeverDisplayed);
    Check(first.text.at({"Subtitle", "subtitle"}) == "1 / 1",
          "reaping invalid menu must prune its pending subtitle suffix");
    f.CloseSession();
}

void PassiveHintAndRootClasses() {
    Check(!SetMenuHudPassiveHint(0, "Hint") && !SetMenuHudPassiveHint(kVote, plg::string("a\0b", 3)) &&
          SetMenuHudPassiveHint(kVote, "Press !nominate to vote") &&
          !SetMenuHudRootClass(kParent, "", true) && !SetMenuHudRootClass(kParent, "bad class", true) &&
          !SetMenuHudRootClass(kParent, "hidden", true) && !SetMenuHudRootClass(kParent, "passive", true) &&
          SetMenuHudRootClass(kParent, "pos-center", true) && SetMenuHudRootClass(kParent, "info-view", true),
          "valid menus must accept custom passive hints and root classes while rejecting reserved/invalid inputs");

    f.Display(kVote);
    Check(first.text.at({"PassiveHint", "passive_hint"}) == "Press !nominate to vote",
          "uncaptured passive menu must render the custom passive hint");
    Check(SetMenuHudPassiveHint(kVote, "") && first.text.at({"PassiveHint", "passive_hint"}) == "Type !vote to vote",
          "clearing passive hint must restore default in place");
    f.CloseSession();

    f.Display(kParent);
    Check(first.classes.at({"MenuRoot", "pos-center"}) && first.classes.at({"MenuRoot", "info-view"}),
          "initial render must apply configured root classes");
    Check(SetMenuHudRootClass(kParent, "pos-center", false) && !first.classes.at({"MenuRoot", "pos-center"}) &&
          first.classes.at({"MenuRoot", "info-view"}),
          "disabling a root class must update active display in place");
    f.CloseSession();
    f.Display(kParent);
    Check(!first.classes.contains({"MenuRoot", "info-view"}) && !first.classes.contains({"MenuRoot", "pos-center"}),
          "closing the last display must forget root classes");
    f.CloseSession();
}

void IdleTimeoutCountdown() {
    f.closeOnSelect = false;
    f.selectOpens = 0;
    f.parentRows = 10;
    Check(!SetMenuHudTimeout(0, 20) && SetMenuHudTimeout(kParent, 20) && SetMenuHudSubtitle(kParent, "Extra"),
          "valid menu must accept idle timeout and manual subtitle suffix");
    f.Display(kParent);
    const auto hud = first.hud;
    const auto captures = f.captures;
    const auto startMs = MenuHudNowMs();
    Check(first.text.at({"Subtitle", "subtitle"}) == "1 / 2 \xC2\xB7 Extra \xC2\xB7 20s",
          "initial display must render combined manual subtitle and timeout countdown");

    TickCustomHudMenus(startMs + 1100);
    Check(first.hud == hud && f.captures == captures &&
          first.text.at({"Subtitle", "subtitle"}) == "1 / 2 \xC2\xB7 Extra \xC2\xB7 19s",
          "1 Hz timeout tick must update subtitle in place without recreating HUD");

    Check(RefreshMenuHud(kSlot, kParent) &&
          first.text.at({"Subtitle", "subtitle"}) == "1 / 2 \xC2\xB7 Extra \xC2\xB7 19s",
          "RefreshCustomHudMenu must preserve remaining timeout deadline");

    f.click(hud, kSlot, "Next");
    const auto pagedMs = MenuHudNowMs();
    Check(first.hud != hud && first.text.at({"Subtitle", "subtitle"}) == "2 / 2 \xC2\xB7 Extra \xC2\xB7 20s",
          "page navigation must renew the idle timeout");

    TickCustomHudMenus(pagedMs + 1100);
    Check(first.text.at({"Subtitle", "subtitle"}) == "2 / 2 \xC2\xB7 Extra \xC2\xB7 19s",
          "countdown must keep ticking after page turn");

    f.click(first.hud, kSlot, "Item1");
    Check(first.text.at({"Subtitle", "subtitle"}) == "2 / 2 \xC2\xB7 Extra \xC2\xB7 20s",
          "stay-open item selection must renew the idle timeout");

    f.events.clear();
    TickCustomHudMenus(MenuHudNowMs() + 25000);
    Check(!first.menu && !first.hud && !first.capture &&
          f.events == std::vector<std::string>{"timeout", "close"},
          "expired idle timeout must cancel the SDK menu with MenuCancelReason::Timeout");

    Check(SetMenuHudTimeout(kParent, 0) && SetMenuHudSubtitle(kParent, ""),
          "clearing timeout and subtitle must succeed");
    f.Display(kParent);
    Check(first.text.at({"Subtitle", "subtitle"}) == "1 / 2",
          "disabled timeout must leave plain page indicator");
    f.CloseSession();
}

int main() {
    try {
        BindSdk();
        StartCustomHudMenu();
        RefreshAndPage();
        Submenu();
        FailedReuse();
        ExitToChat();
        PassiveCapture();
        Footer();
        SharedFooterRequiresRefresh();
        SubtitleSuffix();
        PassiveHintAndRootClasses();
        IdleTimeoutCountdown();
        ShutdownCustomHudMenu();
        Check(f.backends.empty(), "shutdown must unregister both types");
        RegistrationCollision();
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
