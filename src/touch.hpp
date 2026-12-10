// Copyright (C) 2026 Mai Ooizumi
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <cstdint>

namespace funrounds::native::detail {

using EntityTouchPreCallback = std::int32_t (*)(std::int32_t entityHandle, std::int32_t otherHandle);

bool IsTouchAvailable();
bool HookTouch(std::int32_t entityHandle, EntityTouchPreCallback callback);
// Removes only this callback's subscriptions. If the last subscriber leaves
// during dispatch, nested calls see it gone immediately and the next plugin
// update detaches the hook. A failed synchronous detach remains retryable.
bool UnhookTouch(EntityTouchPreCallback callback);
void FlushDeferredTouchDetaches() noexcept;
bool ShutdownTouch() noexcept;
#if defined(FUNROUNDS_NATIVE_LIFECYCLE_PROBE)
bool ProbeTouchUnhookContract(std::int32_t entityHandle) noexcept;
const char* TouchUnhookProbeFailure() noexcept;
#endif

} // namespace funrounds::native::detail
