// Copyright (C) 2026 Mai Ooizumi
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

namespace funrounds::native::detail {

bool ShutdownPoseMove() noexcept;
void FlushDeferredPoseMoveDetaches() noexcept;

} // namespace funrounds::native::detail
