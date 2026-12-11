// Copyright (C) 2026 Mai Ooizumi
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <cmath>

namespace funrounds::native::detail {

constexpr void ReverseHorizontalWish(float (&direction)[3]) noexcept {
    direction[0] = -direction[0];
    direction[1] = -direction[1];
}

template <typename RegisterType, typename SetFloat>
void SetGroundReverseAccelerationRegister(RegisterType xmm0,
                                          RegisterType xmm1,
                                          RegisterType xmm2,
                                          SetFloat&& setFloat,
                                          float acceleration) {
#if defined(__linux__)
    (void)xmm0;
    (void)xmm1;
    setFloat(xmm2, acceleration);
#else
    (void)xmm1;
    (void)xmm2;
    setFloat(xmm0, acceleration);
#endif
}

inline bool IsValidGroundReverseAcceleration(float acceleration) noexcept {
    return std::isfinite(acceleration) && acceleration > 0.0F;
}

} // namespace funrounds::native::detail
