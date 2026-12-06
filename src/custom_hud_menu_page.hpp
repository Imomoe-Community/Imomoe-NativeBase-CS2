// Copyright (C) 2026 Mai Ooizumi
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>

namespace funrounds::native::detail {

constexpr int kMenuHudRows = 8;
constexpr char kMenuHudType[] = "custom_hud";
constexpr char kMenuHudPassiveType[] = "custom_hud_passive";
enum class MenuHudMode { Interactive, Passive };

template<class ActiveMenu, class MenuType, class DefaultType>
std::optional<MenuHudMode> MenuHudSessionMode(int slot, std::uint32_t menu, ActiveMenu activeMenu,
                                              MenuType menuType, DefaultType defaultType) {
    if (activeMenu(slot) != menu) return std::nullopt;
    auto type = menuType(menu);
    if (type.empty()) type = defaultType();
    // S2SDK's menu-type registry is case-insensitive.
    const auto matches = [&](std::string_view name) {
        return std::ranges::equal(std::string_view(type.data(), type.size()), name,
            [](char actual, char expected) { return std::tolower(static_cast<unsigned char>(actual)) == expected; });
    };
    if (matches(kMenuHudType)) return MenuHudMode::Interactive;
    if (matches(kMenuHudPassiveType)) return MenuHudMode::Passive;
    return std::nullopt;
}

enum class MenuHudAction { Item, Previous, Next, Exit, Back, Release };

struct MenuHudSelection {
    MenuHudAction action;
    int item{};
    bool operator==(const MenuHudSelection&) const = default;
};

struct MenuHudPage {
    int offset;
    int rows;
    bool previous;
    bool next;
    bool exit;
    bool back;
    std::array<bool, kMenuHudRows> selectable{};
    std::uint64_t footerRevision{};

    static std::optional<MenuHudPage> Make(int count, int offset, int pagination,
                                            bool previous, bool next, bool exit, bool back) {
        const int size = pagination > 0 ? pagination : count;
        if (size > kMenuHudRows || offset < 0 || offset > count) return std::nullopt;
        return MenuHudPage{offset, std::min(size, count - offset), previous, next, exit, back};
    }

    std::optional<MenuHudAction> CloseAction(MenuHudMode mode) const {
        if (mode == MenuHudMode::Passive) return MenuHudAction::Release;
        if (exit) return MenuHudAction::Exit;
        return std::nullopt;
    }

    std::optional<MenuHudSelection> Resolve(std::string_view button, MenuHudMode mode) const {
        if (button == "Previous" && previous) return MenuHudSelection{MenuHudAction::Previous};
        if (button == "Next" && next) return MenuHudSelection{MenuHudAction::Next};
        if (button == "Back" && back) return MenuHudSelection{MenuHudAction::Back};
        if (button == "Close") {
            if (const auto action = CloseAction(mode)) return MenuHudSelection{*action};
            return std::nullopt;
        }
        if (button.size() == 5 && button.starts_with("Item")) {
            const int row = button.back() - '1';
            if (row >= 0 && row < rows && selectable[static_cast<std::size_t>(row)]) {
                return MenuHudSelection{MenuHudAction::Item, offset + row};
            }
        }
        return std::nullopt;
    }
};

inline std::string CombineMenuHudSubtitleSuffix(std::string_view manual, std::string_view countdown) {
    if (manual.empty()) return std::string(countdown);
    if (countdown.empty()) return std::string(manual);
    std::string combined(manual);
    combined += " \xC2\xB7 ";
    combined += countdown;
    return combined;
}

inline std::string FormatMenuHudSubtitle(int pageNumber, int pageCount, std::string_view suffix) {
    std::string text = std::to_string(pageNumber) + " / " + std::to_string(pageCount);
    if (!suffix.empty()) {
        text += " \xC2\xB7 ";
        text += suffix;
    }
    return text;
}

class MenuHudDisplays {
public:
    struct Display {
        std::uint32_t menu;
        std::uint64_t hud;
        MenuHudPage page;
        std::uint64_t revision;
        MenuHudMode mode;
        bool captured;
    };

    Display* Current(int slot) {
        const auto it = displays_.find(slot);
        return it == displays_.end() ? nullptr : &it->second;
    }

    bool HasMenu(std::uint32_t menu) const {
        return std::ranges::any_of(displays_, [menu](const auto& item) { return item.second.menu == menu; });
    }

    template<class Fn>
    void ForEachMenu(std::uint32_t menu, Fn&& fn) const {
        for (const auto& [slot, display] : displays_) {
            if (display.menu == menu) fn(slot, display);
        }
    }

    template<class Fn>
    void ForEachDisplay(Fn&& fn) const {
        for (const auto& [slot, display] : displays_) {
            fn(slot, display);
        }
    }

    template<class Open, class Render, class Close, class Fallback>
    void ShowPage(int slot, std::uint32_t menu, MenuHudPage page,
                  MenuHudMode mode, bool captured,
                  Open open, Render render, Close close, Fallback fallback) {
        if (const auto* previous = Current(slot)) {
            const auto hud = previous->hud;
            const auto revision = previous->revision;
            auto rendered = page;
            bool updated = false;
            // A click identifies only the HUD and row, not the menu or page.
            if (previous->menu == menu && previous->mode == mode && previous->page.offset == page.offset) {
                try {
                    updated = render(hud, rendered);
                } catch (...) {
                    // A failed write retires the partially updated layout.
                }
            }
            const auto it = displays_.find(slot);
            if (it != displays_.end()) {
                if (it->second.revision != revision) return;
                if (updated) {
                    it->second = Display{menu, hud, rendered, ++revision_, mode, captured};
                    return;
                }
                displays_.erase(it);
                close(hud);
                if (Current(slot)) return;
            }
        }
        OpenPage(slot, menu, page, mode, captured, open, render, close, fallback);
    }

    std::uint64_t Take(int slot, std::uint32_t menu) {
        const auto* display = Current(slot);
        if (!display || display->menu != menu) return 0;
        const auto hud = display->hud;
        displays_.erase(slot);
        return hud;
    }

    template<class OwnsSession, class Close>
    void ReapLost(OwnsSession ownsSession, Close close) {
        for (auto it = displays_.begin(); it != displays_.end();) {
            if (ownsSession(it->first, it->second.menu)) {
                ++it;
                continue;
            }
            const auto [slot, display] = *it;
            it = displays_.erase(it);
            close(slot, display);
        }
    }

    template<class Cancel, class Close>
    void Shutdown(Cancel cancel, Close close) {
        while (!displays_.empty()) {
            const auto [slot, display] = *displays_.begin();
            displays_.erase(displays_.begin());
            close(display.hud);
            cancel(slot, display.menu);
        }
    }

private:
    // Callers retire the old generation before allocating new HUD. An engine
    // listener may open a newer display while allocation dispatches callbacks.
    template<class Open, class Render, class Close, class Fallback>
    void OpenPage(int slot, std::uint32_t menu, MenuHudPage page,
                  MenuHudMode mode, bool captured,
                  Open open, Render render, Close close, Fallback fallback) {
        std::uint64_t hud{};
        try {
            hud = open();
            if (hud && !Current(slot) && render(hud, page) &&
                displays_.emplace(slot, Display{menu, hud, page, revision_ + 1, mode, captured}).second) {
                ++revision_;
                return;
            }
        } catch (...) {
            // Engine setup and allocation failures follow the same retirement path.
        }
        if (hud) close(hud);
        if (!Current(slot)) fallback();
    }

    std::uint64_t revision_{};
    std::map<int, Display> displays_;
};

} // namespace funrounds::native::detail
