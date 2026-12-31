// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>

namespace nuski::app::detail {

// Only a chain of redraws explicitly requested by onFrame is paced. Move
// measured stalls ahead of the next frame, leaving the event loop available.
class RedrawPacer {
    using Clock = std::chrono::steady_clock;
    using Ms = std::chrono::duration<double, std::milli>;
    Clock::time_point last{};
    double delay{};
    bool active{};
public:
    void observe(Clock::time_point now, std::uint64_t waitNs) {
        const double period = Ms(now - last).count();
        last = now;
        if (!active || period < 2 || period > 40 || !waitNs) {
            delay = 0;
            active = waitNs != 0;
            return;
        }
        // Scale the guard and the maximum step to the observed cadence. Back off
        // quickly when drawing, timer jitter or a faster display consumes the slack.
        const double wait = double(waitNs) / 1e6;
        if (wait < period * .08) delay -= (period * .08 - wait) * 1.5;
        if (wait > period * .14) delay += std::min(period * .09, (wait - period * .12) * .25);
        delay = std::clamp(delay, 0., std::min(15., period * .9));
    }

    int remainingMs(Clock::time_point now) const {
        const double spent = std::max(0., Ms(now - last).count());
        return int(std::lround(std::max(0., delay - spent)));
    }
};
} // namespace nuski::app::detail
