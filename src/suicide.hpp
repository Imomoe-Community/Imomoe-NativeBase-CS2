// Copyright (C) 2026 Mai Ooizumi
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <cstdint>

namespace funrounds::native::detail {

using PlayerCanAcquireCallback = std::int32_t (*)(std::int32_t pawnHandle,
                                                   std::int32_t controllerHandle);
using PlayerCanAcquireItemCallback = std::int32_t (*)(std::int32_t pawnHandle,
                                                       std::int32_t controllerHandle,
                                                       std::int32_t itemHandle);

bool HasSuicideSupport();
bool HasPlayerCanAcquireItemSupport();
std::int32_t LookAtWeaponButtonState(std::int32_t pawnHandle);
bool HookPlayerCanAcquire(PlayerCanAcquireCallback callback);
bool UnhookPlayerCanAcquire(PlayerCanAcquireCallback callback);
bool HookPlayerCanAcquireItem(PlayerCanAcquireItemCallback callback);
bool UnhookPlayerCanAcquireItem(PlayerCanAcquireItemCallback callback);
bool ShutdownSuicide() noexcept;
void FlushDeferredSuicideDetaches() noexcept;

} // namespace funrounds::native::detail
