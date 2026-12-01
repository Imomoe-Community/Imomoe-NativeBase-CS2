// Copyright (C) 2026 Mai Ooizumi
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <array>
#include <cstddef>
#include <mutex>

namespace funrounds::native::detail {

class HudVirtualAttachment {
public:
    void Track(bool owned = false) {
        tracked_ = true;
        owned_ = owned;
    }

    template<class Find, class RemoveCallback, class HasCallbacks, class Unhook>
    bool Detach(Find find, RemoveCallback removeCallback, HasCallbacks hasCallbacks, Unhook unhook) {
        if (unconfirmedUnhook_) return false;
        if (!tracked_) return true;
        if (const auto hook = find()) {
            if (!removeCallback(hook)) return false;
            // An unhook failure can remove the registry entry as a side effect.
            // That does not confirm restoration of this object's virtual table.
            if (owned_ && !hasCallbacks(hook) && !unhook()) {
                unconfirmedUnhook_ = true;
                return false;
            }
        }
        tracked_ = false;
        return true;
    }

private:
    bool tracked_{};
    bool owned_{};
    bool unconfirmedUnhook_{};
};

template<std::size_t Count, class Event, class Click, class Map>
bool DetachHudHooks(std::array<bool, Count>& events, Event event, Click click, Map map) {
    bool eventsClean = true;
    for (std::size_t i = 0; i < events.size(); ++i) {
        if (events[i]) {
            if (event(i)) events[i] = false;
            else eventsClean = false;
        }
    }
    const bool clickClean = click();
    const bool mapClean = map();
    return eventsClean && clickClean && mapClean;
}

template<class Recipients, class Disable, class Unregister>
bool DetachHudTransmit(std::mutex& mutex, const Recipients& recipients, Disable disable, Unregister unregister) {
    bool clean = true;
    {
        const std::lock_guard lock(mutex);
        for (const auto& [handle, _] : recipients) {
            if (!disable(handle)) clean = false;
        }
    }
    // The provider's callback must not survive unload, even if an entity failed.
    unregister();
    return clean;
}

} // namespace funrounds::native::detail
