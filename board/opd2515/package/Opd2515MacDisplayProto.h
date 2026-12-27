// SPDX-License-Identifier: BSD-2-Clause-Patent
// The panel follows macOS's own display: powerd's display-off turns it off at WindowServer's black frame, and powerd's
// display-on lights it again. Policy only, shared by Opd2515Buttons.cpp and the host test.
//
// Off by default (kern.opd2515.mac_display_follow, `btn macos on|off|status`). While it is off, every black frame wakes
// macOS's display at once and the touch driver's keepalive (`kbd keepalive`) runs as it is set, as on a kernel without
// it. It follows macOS's display once it is on and opd-unlockd has reported powerd's display state (follows()).
#pragma once

#include <stdint.h>

namespace opd_mac_display {

// macOS turns its display off for display sleep ("Turn display off after" in System Settings) and for "Turn display
// off" (hot corner, pmset displaysleepnow), and WindowServer then swaps a black frame, which the display driver keeps
// off the screen (fb noblank). WindowServer swaps one too when the login window and the desktop change places; only
// powerd's display state tells the two apart. opd-unlockd writes that state to kern.opd2515.mac_display, some 20 ms
// before the black frame, or later on a busy system.
//
// The decision waits until kWaitMs after the black frame, so a display that goes on again at once stays lit. Without a
// report it looks again every kWaitMs until kReportMs after the frame, then wakes the display as the driver does for
// every black frame it keeps off the screen (kWake): the wake is user activity to macOS and cancels the display sleep.
// A frame of the login window and the desktop changing places therefore gets its wake 2 s late, which macOS's display,
// still on, does not notice; a shorter wait would miss an off that powerd reports late.
//
// The camera, an external display and low-power mode keep the panel on (kWhyGuarded), as they hold off the driver's
// idle-off (#57). While the panel follows macOS's display, the touch driver's keepalive goes to macOS only while one of
// them is in use (keepaliveSent), so that macOS's display sleep does not come then and the external display stays on;
// the guard on the black frame covers "Turn display off", which no keepalive holds off. That idle-off and macOS's display sleep are alternatives that read the
// same "Turn display off after" time: the idle-off, opt-in, exists for installs where something holds macOS's display
// on (AutoLogin's desktop-awake), and with both active whichever comes first turns the panel off.
constexpr uint32_t kOffBeforeMs    = 250u;  // a report may come this long before the frame, which queues behind the last one
constexpr uint32_t kWaitMs         = 40u;
constexpr uint32_t kReportMs       = 2000u;
constexpr uint32_t kSettleMs       = 1000u; // an off counts only this long after the latest on and after the panel lit up
constexpr uint32_t kFirstOffHoldMs = 1000u; // an off with no on before it counts once it has stood this long

enum Action : uint32_t {
    kWake = 0u, // keep the picture and wake macOS's display
    kOff  = 1u, // turn the panel off without a lock request
    kWait = 2u, // keep the picture and decide again kWaitMs later
    kKeep = 3u, // keep the picture: macOS turned its display on again by itself
};

enum Why : uint32_t {
    kWhyReport   = 0u, // powerd reported the display off
    kWhyPanelOff = 1u, // the panel is off already
    kWhyJustLit  = 2u, // the panel has been on for less than kSettleMs
    kWhyOnAgain  = 3u, // powerd reported the display on after the frame
    kWhyNoReport = 4u, // no display-off near the frame, until kReportMs after it
    kWhyTooSoon  = 5u, // a display-off near the frame, but too close to an on, or with no on before it
    kWhyGuarded  = 6u, // powerd reported the display off, but the camera, an external display or low-power mode is in use
    kWhyNotFollowing = 7u, // the panel does not follow macOS's display (follows())
    kWhyCount    = 8u,
};

inline const char *whyName(uint32_t why) {
    constexpr const char *kNames[kWhyCount] = { "powerd-off", "panel-already-off", "panel-just-lit", "macos-on-again",
                                                "no-report", "off-too-close-to-on", "camera-dp-or-lpm", "not-following" };
    return why < kWhyCount ? kNames[why] : "?";
}
inline const char *actionName(uint32_t action) {
    return action == kOff ? "OFF" : action == kKeep ? "keep" : action == kWait ? "wait" : "wake";
}

// powerd's latest on and off, on the frame's clock; 0 when there was none.
struct Signal {
    uint64_t onMs;
    uint64_t offMs;
};

struct BlankInput {
    bool     screenOff;
    uint64_t sinceOnMs; // at the frame, since the panel lit up
    uint64_t nowMs;
    uint64_t blankMs;
    Signal   display;
    bool     guarded; // the camera, an external display or low-power mode is in use
    bool     follows; // follows()
};

struct Decision {
    Action action;
    Why    why;
};

inline bool offNearBlank(const Signal &s, uint64_t blankMs) {
    return s.offMs != 0u && s.offMs + kOffBeforeMs >= blankMs;
}
inline bool offFollowsOn(const Signal &s, uint64_t blankMs) {
    return offNearBlank(s, blankMs) && s.offMs >= s.onMs + kSettleMs;
}
inline bool offCounts(const Signal &s, uint64_t blankMs, uint64_t nowMs) {
    return offFollowsOn(s, blankMs) && (s.onMs != 0u || nowMs >= s.offMs + kFirstOffHoldMs);
}
inline bool offHeld(const Signal &s, uint64_t blankMs, uint64_t nowMs) {
    return offFollowsOn(s, blankMs) && !offCounts(s, blankMs, nowMs);
}

inline Decision decide(const BlankInput &in) {
    if (!in.follows) return { kWake, kWhyNotFollowing };
    if (in.screenOff) return { kWake, kWhyPanelOff };
    if (in.nowMs < in.blankMs + kWaitMs) return { kWait, kWhyNoReport };
    const bool lit = in.sinceOnMs >= kSettleMs;
    if (lit && offCounts(in.display, in.blankMs, in.nowMs)) return in.guarded ? Decision{ kWake, kWhyGuarded } : Decision{ kOff, kWhyReport };
    if (in.display.onMs >= in.blankMs && in.display.onMs >= in.display.offMs) return { kKeep, kWhyOnAgain };
    if (!offNearBlank(in.display, in.blankMs))
        return { in.nowMs < in.blankMs + kReportMs ? kWait : kWake, kWhyNoReport };
    if (lit && offHeld(in.display, in.blankMs, in.nowMs)) return { kWait, kWhyTooSoon };
    return { kWake, lit ? kWhyTooSoon : kWhyJustLit };
}

// The black frame that waits for a decision, shared by the display's work loop and the decision's thread call. The
// first frame holds it through every kWait until a final decision, which covers the frames that came meanwhile. A
// frame that comes while the final decision is being made gets one of its own: slotSettle returns it.
struct BlankSlot {
    uint64_t at;     // 0 when no frame waits
    uint64_t latest; // the latest frame that asked to wait
    uint32_t arms;   // frames that asked to wait
};

// A kept frame asks for a decision. True: it holds the slot, and its decision has to be scheduled.
inline bool slotArm(BlankSlot &s, uint64_t at) {
    __atomic_store_n(&s.latest, at, __ATOMIC_SEQ_CST);
    __atomic_fetch_add(&s.arms, 1u, __ATOMIC_SEQ_CST);
    uint64_t none = 0u;
    return __atomic_compare_exchange_n(&s.at, &none, at, false, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
}

// The frame to decide about now, 0 for none, and the count of frames that asked so far.
inline uint64_t slotPeek(BlankSlot &s, uint32_t *arms) {
    *arms = __atomic_load_n(&s.arms, __ATOMIC_SEQ_CST);
    return __atomic_load_n(&s.at, __ATOMIC_SEQ_CST);
}

// After the decision about `at`: kWait keeps the slot for the next look. Any other decision frees it and returns a frame
// that asked after slotPeek, 0 when none did; that frame needs slotArm again.
inline uint64_t slotSettle(BlankSlot &s, uint64_t at, uint32_t arms, Action action) {
    if (action == kWait) return 0u;
    uint64_t held = at;
    (void)__atomic_compare_exchange_n(&s.at, &held, 0u, false, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
    return __atomic_load_n(&s.arms, __ATOMIC_SEQ_CST) != arms ? __atomic_load_n(&s.latest, __ATOMIC_SEQ_CST) : 0u;
}

// powerd's display state as opd-unlockd writes it, in mach time; 0 when there was none.
struct Report {
    uint64_t onAt;
    uint64_t offAt;
    uint32_t ons;
    uint32_t offs;
    uint32_t writes; // every write, also one that changes nothing
    int32_t  state = -1; // -1 until the first write, then 0 = off, 1 = on
};

// Only a change is an event: opd-unlockd writes the state again when it starts. True: the state changed.
inline bool reportNote(Report &r, bool on, uint64_t at) {
    if (__atomic_exchange_n(&r.state, on ? 1 : 0, __ATOMIC_ACQ_REL) == (on ? 1 : 0)) return false;
    __atomic_store_n(on ? &r.onAt : &r.offAt, at, __ATOMIC_SEQ_CST);
    __atomic_fetch_add(on ? &r.ons : &r.offs, 1u, __ATOMIC_RELAXED);
    return true;
}

// A write of opd-unlockd. True: the state changed.
inline bool reportWrite(Report &r, bool on, uint64_t at) {
    __atomic_fetch_add(&r.writes, 1u, __ATOMIC_RELAXED);
    return reportNote(r, on, at);
}

// Whether the panel follows macOS's display: the switch is on and opd-unlockd has reported powerd's display state.
constexpr bool follows(bool enabled, int32_t state) { return enabled && state != -1; }

// Whether a keepalive that is due goes to macOS.
constexpr bool keepaliveSent(bool following, bool guarded) { return !following || guarded; }

// Whether macOS's display on lights a panel that went off for macOS (Opd2515ButtonsProto.h macLightsPanel decides
// whether it is still such a panel). A closed cover keeps it off.
constexpr bool relights(int32_t state, bool coverClosed) {
    return state == 1 && !coverClosed;
}

} // namespace opd_mac_display
