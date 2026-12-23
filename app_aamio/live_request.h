// SPDX-License-Identifier: MIT
#pragma once

namespace adv {
// The sole network worker owns this flag. Only its background poll uses
// non-blocking HTTP. Foreground actions retain the normal request path.
inline bool liveRequest = false;
struct LiveRequestScope {
    bool previous;
    explicit LiveRequestScope(bool active) : previous(liveRequest) { liveRequest = active; }
    ~LiveRequestScope() { liveRequest = previous; }
    LiveRequestScope(const LiveRequestScope&) = delete;
    LiveRequestScope& operator=(const LiveRequestScope&) = delete;
};
}
