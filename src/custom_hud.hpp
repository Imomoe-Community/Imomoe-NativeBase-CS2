// Copyright (C) 2026 Mai Ooizumi
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <cstdint>

#include <plg/string.hpp>
#include <plugin_export.h>

using CustomHudMenuToggleCallback = void (*)(std::int32_t slot, std::uint32_t menuId);

extern "C" PLUGIN_API std::uint64_t HudRegisterOwner(
    void (*onClick)(std::uint64_t, std::int32_t, const plg::string&),
    void (*onClosed)(std::uint64_t, std::int32_t, std::int32_t));
extern "C" PLUGIN_API void HudUnregisterOwner(std::uint64_t owner);
extern "C" PLUGIN_API std::uint64_t HudOpen(std::uint64_t owner, std::int32_t slot, const plg::string& resource);
extern "C" PLUGIN_API std::uint64_t HudOpenConnection(std::uint64_t owner, std::int32_t slot, const plg::string& resource);
extern "C" PLUGIN_API bool HasHudCapture(std::int32_t slot);
extern "C" PLUGIN_API void HudClose(std::uint64_t hud);
extern "C" PLUGIN_API bool HudSetClass(std::uint64_t hud, const plg::string& panel,
                                       const plg::string& name, bool enabled);
extern "C" PLUGIN_API bool HudSetText(std::uint64_t hud, const plg::string& panel,
                                      const plg::string& variable, const plg::string& value);

namespace funrounds::native::detail {

void StartCustomHud();
bool ShutdownCustomHud();
void StartCustomHudMenu();
void ShutdownCustomHudMenu();
void ReapLostCustomHudMenus();
std::uint64_t MenuHudNowMs();
void TickCustomHudMenus(std::uint64_t nowMs);
std::uint64_t OpenMenuHud(std::uint64_t owner, int slot, const plg::string& resource);
bool SetCaptureForHud(std::uint64_t id, bool enabled, bool replace);
bool RefreshMenuHud(int slot, std::uint32_t menu);
bool SetMenuHudCapture(int slot, std::uint32_t menu, bool captured);
bool SetMenuHudToggle(std::uint32_t menu, const plg::string& label, bool checked, CustomHudMenuToggleCallback onToggle);
bool SetMenuHudSubtitle(std::uint32_t menu, const plg::string& subtitle);
bool SetMenuHudTimeout(std::uint32_t menu, std::int32_t timeoutSeconds);
bool SetMenuHudPassiveHint(std::uint32_t menu, const plg::string& hint);
bool SetMenuHudRootClass(std::uint32_t menu, const plg::string& className, bool enabled);

} // namespace funrounds::native::detail
