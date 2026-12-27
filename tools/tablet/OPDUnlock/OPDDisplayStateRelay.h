// SPDX-License-Identifier: BSD-2-Clause-Patent
// What opd-unlockd writes to kern.opd2515.mac_display. The display driver sees a black frame both when macOS turns the
// display off and when the login window and the desktop change places; only powerd's display state tells them apart.
#pragma once
#include <stdint.h>

namespace opd_display_state {

// powerd posts it when the display state changes, and only then. The state is read as 0 for on and 3 for off; that
// meaning is not documented by Apple and has not been checked on the tablet against `pmset -g log` or a display that
// visibly goes off (on the tablet: `notifyutil -g com.apple.powerd.assertionpolicy` with the display on, then after
// `pmset displaysleepnow`). The driver acts on it only with kern.opd2515.mac_display_follow on. notifyd lets any
// process set a name's state unless the name's owner restricts it, and it is not known whether powerd restricts this one
// (on the tablet, as a user: `notifyutil -s com.apple.powerd.assertionpolicy 3`, then `notifyutil -g` shows whether it
// took). A false off counts only at a black frame of WindowServer, and a false on only lights a panel that went off for
// macOS; neither unlocks anything.
constexpr char kPolicyNotification[] = "com.apple.powerd.assertionpolicy";
constexpr char kSysctl[] = "kern.opd2515.mac_display";

constexpr int kOff = 0, kOn = 1, kNothing = -1;

// `starting`: read when the daemon starts, not after a notification. A display that is off then went off some time ago;
// written now, it would look like a request to turn the panel off.
constexpr int valueToWrite(uint64_t policy, bool starting) {
    return policy == 0 ? kOn : policy == 3 && !starting ? kOff : kNothing;
}

void start();

} // namespace opd_display_state
