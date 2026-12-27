// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once

// Values from the OPD2515 PM / launchd / PAN captures and DSI PHY 0x148.
// These tests drive the same transitions as the daemon and the kernel worker.
#include "Opd2515IdleDisplayProto.h"
#include "Opd2515DisplayProto.h"
#include "OPDIdleDisplayPreferences.h"
#include "OPDIdleDisplayStatus.h"
#include "Opd2515MacDisplayProto.h"
#include "OPDDisplayStateRelay.h"
#include <stdio.h>
#include <initializer_list>
#include <assert.h>
#include <string.h>

namespace idle_display_tests {
using namespace opd_idle;

// The panel follows macOS's display (Opd2515MacDisplayProto.h), run the way Opd2515Buttons.cpp runs it. Times are
// milliseconds. Returns the number of failed checks.
namespace mac {
using namespace opd_mac_display;

// A black frame at 60 s on a panel that has been on for a minute and follows macOS's display; powerd reported the
// display on at 1 s.
inline BlankInput frame() { return { false, 60000u, 60000u, 60000u, { 1000u, 0u }, false, true }; }

template <typename Change> Decision at(uint64_t lateMs, Change change) {
    BlankInput in = frame();
    in.nowMs = in.blankMs + lateMs;
    change(in);
    return decide(in);
}
inline bool is(Decision d, opd_mac_display::Action a, opd_mac_display::Why w) { return d.action == a && d.why == w; }

// The slot the display's work loop and the decision's thread call share.
struct Rig {
    BlankSlot slot = {};
    BlankInput in = frame();
    uint64_t timer = 0u; // when the decision's thread call is due, 0 when it is not
    Decision last = {};
    uint32_t decisions = 0u;
    void arm(uint64_t t) { if (slotArm(slot, t)) timer = t + kWaitMs; }
    void blank(uint64_t t) { arm(t); }
    template <typename During> void look(uint64_t now, During during) {
        timer = 0u;
        uint32_t arms = 0u;
        const uint64_t t = slotPeek(slot, &arms);
        if (t == 0u) return;
        BlankInput d = in;
        d.blankMs = t;
        d.nowMs = now;
        last = decide(d);
        during();
        const uint64_t next = slotSettle(slot, t, arms, last.action);
        if (last.action == kWait) timer = now + kWaitMs;
        else decisions++;
        if (next != 0u) arm(next);
    }
    void look(uint64_t now) { look(now, [] {}); }
    void runUntil(uint64_t until) { while (timer != 0u && timer <= until) look(timer); }
};

inline int run() {
    int failures = 0;
    auto check = [&](bool ok, const char *name) {
        if (!ok) { printf("FAIL mac_display: %s\n", name); ++failures; }
    };
    using In = BlankInput;
    // Display sleep or "Turn display off": powerd's off before or after the frame turns the panel off after the wait.
    check(is(at(40u, [](In &i) { i.display.offMs = 59980u; }), kOff, kWhyReport), "off 20 ms before the frame");
    check(is(at(600u, [](In &i) { i.display.offMs = 60550u; }), kOff, kWhyReport), "off late in the wait");
    check(is(at(1999u, [](In &i) { i.display.offMs = 61990u; }), kOff, kWhyReport), "off just before 2 s");
    check(at(0u, [](In &i) { i.display.offMs = 59990u; }).action == kWait &&
          at(39u, [](In &i) { i.display.offMs = 59990u; }).action == kWait, "always waits kWaitMs");
    check(is(at(40u, [](In &i) { i.display.offMs = 59750u; }), kOff, kWhyReport) &&
          is(at(2000u, [](In &i) { i.display.offMs = 59749u; }), kWake, kWhyNoReport), "kOffBeforeMs bound");
    // The login window and the desktop change places: no report. The display is woken, as before, 2 s after the frame.
    bool waits = true;
    for (uint64_t late = 40u; late < kReportMs; late += 40u) waits &= at(late, [](In &) {}).action == kWait;
    check(waits && is(at(2000u, [](In &) {}), kWake, kWhyNoReport), "no report: wait, then wake at 2 s");
    check(is(at(2000u, [](In &i) { i.display = {}; }), kWake, kWhyNoReport), "no relay at all: wake at 2 s");
    check(is(at(600u, [](In &i) { i.display.onMs = 60550u; }), kKeep, kWhyOnAgain), "on again after the frame");
    check(is(at(40u, [](In &i) { i.display = { 59900u, 59800u }; }), kWake, kWhyTooSoon), "off then on before the frame");
    check(is(at(40u, [](In &i) { i.display = { 59001u, 60000u }; }), kWake, kWhyTooSoon) &&
          is(at(40u, [](In &i) { i.display = { 59000u, 60000u }; }), kOff, kWhyReport), "off kSettleMs after an on");
    // The first report is an off: it counts once it has stood kFirstOffHoldMs.
    check(is(at(40u, [](In &i) { i.display = { 0u, 60000u }; }), kWait, kWhyTooSoon) &&
          is(at(999u, [](In &i) { i.display = { 0u, 60000u }; }), kWait, kWhyTooSoon) &&
          is(at(1000u, [](In &i) { i.display = { 0u, 60000u }; }), kOff, kWhyReport), "first off holds 1 s");
    check(is(at(2900u, [](In &i) { i.display = { 0u, 61900u }; }), kOff, kWhyReport), "late first off past 2 s");
    // A frame right after the panel lit up, and a panel that is off already (the existing wake path does nothing then).
    check(is(at(40u, [](In &i) { i.sinceOnMs = 999u; i.display.offMs = 60000u; }), kWake, kWhyJustLit) &&
          is(at(40u, [](In &i) { i.sinceOnMs = 1000u; i.display.offMs = 60000u; }), kOff, kWhyReport), "just lit");
    check(is(at(0u, [](In &i) { i.screenOff = true; i.display.offMs = 60000u; }), kWake, kWhyPanelOff), "panel off");
    // A video call, an external display or low-power mode: macOS's display off is not followed, the display is woken.
    check(is(at(40u, [](In &i) { i.guarded = true; i.display.offMs = 59980u; }), kWake, kWhyGuarded) &&
          at(40u, [](In &i) { i.guarded = true; }).action == kWait &&
          is(at(600u, [](In &i) { i.guarded = true; i.display.onMs = 60550u; }), kKeep, kWhyOnAgain), "guards");
    // The switch off (the default): every frame wakes macOS's display at once, as on a kernel without the switch.
    check(is(at(0u, [](In &i) { i.follows = false; i.display.offMs = 59980u; }), kWake, kWhyNotFollowing) &&
          is(at(40u, [](In &i) { i.follows = false; i.display.offMs = 59980u; }), kWake, kWhyNotFollowing) &&
          is(at(0u, [](In &i) { i.follows = false; }), kWake, kWhyNotFollowing), "not following: wake at once");
    check(!follows(false, -1) && !follows(false, 0) && !follows(true, -1) && follows(true, 0) && follows(true, 1),
          "follows once switched on and reported");
    // The touch driver's keepalive: as set while the panel does not follow; while it follows, only under a guard.
    check(keepaliveSent(false, false) && keepaliveSent(false, true) && keepaliveSent(true, true) &&
          !keepaliveSent(true, false), "keepalive");
    bool names = strcmp(whyName(kWhyCount), "?") == 0 && strcmp(actionName(kOff), "OFF") == 0;
    for (uint32_t a = 0; a < kWhyCount; ++a)
        for (uint32_t b = 0; b < a; ++b) names &= strcmp(whyName(a), whyName(b)) != 0;
    check(names, "every reason has its own name");

    // Frames that come in the wait leave the first frame in the slot; its decision covers them.
    Rig r;
    r.in.display = { 0u, 59900u };
    r.blank(60000u);
    check(r.slot.at == 60000u && r.timer == 60040u, "first frame arms the slot");
    r.runUntil(60400u);
    r.look(r.timer, [&] { r.blank(60420u); });
    for (uint64_t t = 60500u; t < 60900u; t += 7u) r.blank(t);
    check(r.last.action == kWait && r.slot.at == 60000u && r.slot.latest == 60899u, "later frames do not replace it");
    r.runUntil(61000u);
    check(is(r.last, kOff, kWhyReport) && r.decisions == 1u && r.slot.at == 0u && r.timer == 0u, "one final decision");
    // A frame that comes while a final decision is being made gets one of its own.
    Rig k;
    k.blank(60000u);
    k.in.display.onMs = 60100u;
    k.look(60140u, [&] { k.blank(60141u); });
    check(k.last.action == kKeep && k.slot.at == 60141u && k.timer == 60181u, "frame during the decision re-arms");
    k.runUntil(62141u);
    check(is(k.last, kWake, kWhyNoReport) && k.decisions == 2u && k.slot.at == 0u, "its own decision follows");

    // opd-unlockd's writes: only a change is an event.
    Report rep = {};
    check(rep.state == -1 && !relights(rep.state, false), "nothing before the first write");
    check(reportNote(rep, true, 300u) && !reportNote(rep, true, 310u) && rep.onAt == 300u && rep.ons == 1u,
          "a repeated on is no event");
    check(reportNote(rep, false, 400u) && !reportNote(rep, false, 410u) && rep.offAt == 400u && rep.offs == 1u &&
          rep.state == 0 && !relights(rep.state, false), "off");
    check(reportNote(rep, true, 500u) && relights(rep.state, false) && !relights(rep.state, true), "on relights unless covered");
    // A write of opd-unlockd is counted; a repeated state changes nothing.
    Report w = {};
    check(reportWrite(w, true, 100u) && !reportWrite(w, true, 110u) && w.writes == 2u, "the first write, an on");
    check(reportWrite(w, false, 200u) && !reportWrite(w, false, 210u) && w.offs == 1u && w.writes == 4u, "later writes");

    // What opd-unlockd writes for powerd's state; at its start an off is not written.
    using namespace opd_display_state;
    check(valueToWrite(0u, false) == kOn && valueToWrite(3u, false) == opd_display_state::kOff && valueToWrite(0u, true) == kOn &&
          valueToWrite(3u, true) == kNothing && valueToWrite(1u, false) == kNothing, "relay values");
    return failures;
}
} // namespace mac

inline void testTransitions(Sample v) {
    Policy p;
    v.hw.modeToken = 0;
    assert(p.step(v) == Action::None && p.state == State::DISABLED);
    v.hw.modeToken = 5;
    assert(p.step(v) == Action::WouldOff);
    v.nowMs += 61000;
    assert(p.step(v) == Action::None); // only once per idle interval
    v.hw.modeToken = 10;
    assert(p.step(v) == Action::Lock);
    v.nowMs += 200;
    v.uiClaimed = true;
    v.session = Session::Transition;
    assert(p.step(v) == Action::None && p.state == State::LOCK_PENDING);
    v.nowMs += 4000;
    v.session = Session::Locked;
    assert(p.step(v) == Action::None && p.state == State::OFF_PENDING);

    // A second, independent sample is mandatory after lock confirmation.
    v.nowMs += 200;
    auto veto = [&](Sample updated) {
        Policy copy = p;
        assert(copy.step(updated) == Action::None && !copy.confirming());
    };
    for (auto signal : {&Hardware::dp, &Hardware::camera, &Hardware::inputBusy, &Hardware::lpm}) {
        Sample busy = v;
        busy.hw.*signal = true;
        veto(busy);
    }
    Sample changed = v;
    changed.hw.activity++;
    veto(changed);
    changed = v;
    changed.hw.modeToken += 8; // disabled and re-enabled between polls
    veto(changed);
    changed = v;
    changed.supply = Supply::Battery;
    veto(changed);
    changed = v;
    changed.timeout = 0;
    veto(changed);
    changed = v;
    changed.session = Session::Desktop;
    veto(changed);
    changed = v;
    changed.clear = false;
    veto(changed);
    changed = v;
    changed.hidIdle = 0;
    veto(changed);
    assert(p.step(v) == Action::Submit);
    const Request r = p.pending;
    assert(validate(v.hw, r, v.nowMs) == Reject::None);
    assert(validate(v.hw, r, v.nowMs - 1) == Reject::Expired);
    assert(validate(v.hw, r, v.nowMs + r.ttlMs) == Reject::Expired);
    Hardware hw = v.hw;
    hw.activity++;
    assert(validate(hw, r, v.nowMs) == Reject::Input);
    hw = v.hw;
    hw.lpm = true;
    assert(validate(hw, r, v.nowMs) == Reject::LPM);
    hw.lpm = false;
    hw.dp = true;
    assert(validate(hw, r, v.nowMs) == Reject::DP);
    hw.dp = false;
    hw.camera = true;
    assert(validate(hw, r, v.nowMs) == Reject::Camera);
    assert(p.step(v) == Action::None);
    v.hw.screenOff = true;
    v.hw.epoch++;
    assert(p.step(v) == Action::None && p.state == State::SCREEN_OFF);
    v.hw.screenOff = false;
    v.hw.epoch++;
    v.hw.wakeAge = 0;
    assert(p.step(v) == Action::None && p.state == State::WAKING);
    v.session = Session::Desktop;
    assert(p.step(v) == Action::None && p.state == State::MONITORING);
    v.hw.wakeAge = 900;
    v.timeout = 60;
    assert(p.step(v) == Action::None);
    v.nowMs += 9999;
    assert(p.step(v) == Action::None);
    v.nowMs++;
    assert(p.step(v) == Action::Lock);
    v.nowMs += kIntentMs;
    v.uiClaimed = false;
    assert(p.step(v) == Action::None && p.state == State::BLOCKED);
    assert(p.step(v) == Action::None); // no lock retry storm
}

inline int run() {
    int failures = 0;
    auto check = [&](int n, bool ok, const char *name) {
        if (!ok) {
            printf("T%02d FAIL %s\n", n, name);
            ++failures;
        }
    };
    const Preference battery{true, 5}, ac{true, 10};
    const Hardware hw{7, 123, 6, 900, false, false, false, false, false};
    const Request request{7, 123, 6, 91, 900000, 500, 1};
    auto sample = [&](Supply supply, uint64_t idle) {
        return Sample{hw, supply, timeoutSec(supply, battery, ac), idle, 900000,
                      Session::Desktop, true, false};
    };
    auto due = [&](Supply supply, uint64_t idle) {
        return Policy{}.step(sample(supply, idle)) == Action::Lock;
    };
    check(1, !due(Supply::Battery, 299), "battery before 5 min");
    check(2, due(Supply::Battery, 300), "battery due");
    check(3, !due(Supply::AC, 599), "AC before 10 min");
    check(4, due(Supply::AC, 600), "AC due");
    Sample s = sample(Supply::AC, 86400);
    s.hw.wakeAge = 86400;
    s.timeout = timeoutSec(Supply::AC, battery, {true, 0});
    check(5, s.timeout == 0 && Policy{}.step(s) == Action::None, "never");
    Policy trace;
    int locks = 0;
    // Silent PM activity at 45s intervals leaves HIDIdleTime increasing.
    for (unsigned sec : {488u, 533u, 578u, 599u, 600u, 614u}) {
        s = sample(Supply::AC, sec);
        s.nowMs += (sec - 488) * 1000;
        if (trace.step(s) == Action::Lock) ++locks;
    }
    check(6, locks == 1, "PM refresh must not reset idle or reissue lock");
    constexpr Identity awake{310, 12345};
    constexpr auto display = "PreventUserIdleDisplaySleep";
    const bool own = assertionBlocks(awake, 310, 255, display);
    check(7, !own, "verified desktop-awake");
    check(8, !own && assertionBlocks(awake, 747, 255, display) &&
             assertionBlocks(awake, 747, 255, nullptr, display) &&
             assertionBlocks(awake, 310, 255, "UserIsActive", display), "310 + UU 747");
    check(9, assertionBlocks(awake, 901, 255, display), "manual caffeinate -d");
    check(10, assertionBlocks(awake, 902, 255, display), "other root job same argv");
    check(11, assertionBlocks(awake, 903, 255, "NoDisplaySleepAssertion"), "old alias");
    check(12, !assertionBlocks(awake, 903, 0, display), "level off");
    check(13, !assertionBlocks(awake, 119, 255, "NetworkClientActive") &&
              !assertionBlocks(awake, 119, 255, "PreventUserIdleSystemSleep") &&
              !assertionBlocks(awake, 119, 255, "PreventSystemSleep"), "non-display assertions");
    check(14, !sameJob(awake, {304, 12345}) && !sameJob(awake, {310, 999}) &&
              !sameJob({}, {}) && assertionBlocks({}, 310, 255, display), "job changed or unverified");
    check(15, assertionBlocks(awake, 119, 255, "InternalPreventDisplaySleep"), "powerd delay");
    const DisplayPort dock{2, 4, false, false, false, false, false, false};
    check(16, !activeDisplay(dock), "o=2 pin=4 HPD low without output");
    bool all = true;
    for (auto signal : {&DisplayPort::hpd, &DisplayPort::link, &DisplayPort::s2,
                        &DisplayPort::dpu, &DisplayPort::audio, &DisplayPort::training}) {
        auto dp = dock;
        dp.*signal = true;
        all &= activeDisplay(dp);
    }
    check(17, all, "HPD, link, S2, DPU, audio or training");
    Hardware changed = hw;
    changed.screenOff = true;
    check(18, validate(changed, request, 900001) == Reject::Off, "already off");
    changed.screenOff = false;
    changed.epoch += 2;
    check(19, validate(changed, request, 900001) == Reject::Epoch, "epoch after physical wake");
    s = sample(Supply::Battery, 900);
    s.hw.wakeAge = 1;
    check(20, Policy{}.step(s) == Action::None, "wake age caps stale HID idle");
    auto canceled = [&](bool claimed, bool clear, unsigned elapsed) {
        Policy p;
        Sample v = sample(Supply::Battery, 301);
        if (p.step(v) != Action::Lock) return false;
        v.session = Session::Locked;
        v.uiClaimed = claimed;
        v.clear = clear;
        v.nowMs += elapsed;
        return p.step(v) == Action::None && p.state == State::BLOCKED;
    };
    check(21, canceled(false, true, 100) && canceled(true, true, 9000), "missing UI or expired lock");
    check(22, canceled(true, false, 200), "new assertion during lock");
    changed = hw;
    changed.modeToken = 8;
    check(23, validate(changed, request, 900001) == Reject::Disabled, "hot disable");
    check(24, !fiveLanes(opd2515_disp::dsiPhyLanesInUlps(0x10)) &&
              fiveLanes(opd2515_disp::dsiPhyLanesInUlps(0)) && !fiveLanes(0xff) &&
              !panelSleepComplete(3, 31, 31) && !panelSleepComplete(7, 15, 31) &&
              !panelSleepComplete(7, 31, 15) && panelSleepComplete(7, 31, 31), "0x0f vs 0x1f");
    check(25, timeoutSec(Supply::Battery, {false, 5}, ac) == UINT64_MAX &&
              timeoutSec(Supply::AC, battery, {true, -1}) == UINT64_MAX &&
              timeoutSec(Supply::AC, battery, {true, INT64_MAX}) == UINT64_MAX &&
              timeoutSec(Supply::Unknown, battery, ac) == UINT64_MAX, "bad preference or supply");
    Console cold{0, 0, false, true, false, true, true, false};
    Console takeover{501, 18, true, false, true, true, false, true};
    Console shield{501, 18, true, true, true, true, false, false};
    Console switched{501, 18, true, false, false, true, true, false};
    check(26, classify(cold, 0, 0) != Session::Desktop &&
              classify(shield, 501, 18) == Session::Locked &&
              classify(shield, 0, 0) == Session::Locked &&
              classify(switched, 0, 0) == Session::Locked &&
              classify(switched, 501, 18) == Session::Locked &&
              classify(switched, 501, 19) == Session::Other &&
              classify(takeover, 501, 18) == Session::Other, "loginwindow or takeover");
    testTransitions(sample(Supply::AC, 600));
    s = sample(Supply::AC, 86400);
    s.hw.modeToken = kDefaultMode;
    check(27, s.hw.mode() == 0 && Policy{}.step(s) == Action::None, "disabled on first boot");
    s.hw.modeToken = nextModeToken(s.hw.modeToken, modeForEnabled(true));
    bool never = true;
    for (auto source : {Supply::AC, Supply::Battery}) {
        Policy p;
        s.supply = source;
        s.timeout = timeoutSec(source, {true, 0}, {true, 0});
        for (unsigned i = 0; i < 3; ++i) {
            s.nowMs += 86400000;
            never &= p.step(s) == Action::None && p.state == State::MONITORING && !p.pending.seq;
        }
    }
    check(28, never, "never sleep on either source when enabled");
    s = sample(Supply::Battery, 900);
    s.hw.modeToken = nextModeToken(kDefaultMode, modeForEnabled(true));
    Policy toggle;
    const bool started = toggle.step(s) == Action::Lock;
    const auto stale = toggle.pending;
    s.hw.modeToken = nextModeToken(s.hw.modeToken, modeForEnabled(false));
    check(29, started && s.hw.mode() == 0 && toggle.step(s) == Action::None &&
              toggle.state == State::DISABLED && !toggle.pending.seq, "UI off cancels pending lock");
    s.hw.modeToken = nextModeToken(s.hw.modeToken, modeForEnabled(true));
    s.nowMs += 61000;
    check(30, s.hw.mode() == 2 && stale.modeToken != s.hw.modeToken &&
              toggle.step(s) == Action::Lock, "UI on starts a fresh generation");
    check(31, preferenceMode({}) == 0 && preferenceMode("{}") == 0 &&
              preferenceMode(R"({"other":0})") == 0, "missing file or field");
    check(32, preferenceMode(R"({"mode":0})") == 0 && preferenceMode(" { \"mode\" : 1 }\n") == 1 &&
              preferenceMode(R"({"mode":2})") == 2 && preferenceMode(encodePreference(0)) == 0 &&
              preferenceMode(encodePreference(1)) == 1 && preferenceMode(encodePreference(2)) == 2,
              "persisted off, observe and enforce");
    bool rejected = true;
    for (auto bad : {"{", "{\"mode\":0", "null", R"({"mode":-1})", R"({"mode":3})",
                     R"({"mode":0.5})", R"({"mode":"0"})", R"({"mode":false})",
                     R"({"mode":0,"mode":1})", R"({"mode":0}x)", R"({"mode":01})"})
        rejected &= preferenceMode(bad) == 0;
    check(33, rejected, "corrupt preference falls back to off");
    Policy saver;
    s = sample(Supply::Battery, 299);
    s.session = Session::Locked;
    bool waited = saver.step(s) == Action::None;
    s.hidIdle++;
    s.nowMs += 1000;
    check(34, waited && saver.step(s) == Action::Submit &&
              validate(s.hw, saver.pending, s.nowMs) == Reject::None, "screen saver locked first");

    s.hw.screenOff = true;
    ++s.hw.epoch;
    bool slept = saver.step(s) == Action::None && saver.state == State::SCREEN_OFF;
    s.hw.screenOff = false;
    ++s.hw.epoch;
    s.hw.wakeAge = 0;
    bool woke = saver.step(s) == Action::None && saver.state == State::WAKING;
    s.hw.wakeAge = 299;
    s.nowMs += 299000;
    waited = saver.step(s) == Action::None;
    ++s.hw.wakeAge;
    s.nowMs += 1000;
    check(35, slept && woke && waited && saver.step(s) == Action::Submit &&
              validate(s.hw, saver.pending, s.nowMs) == Reject::None, "locked power-key wake, idle again");

    Policy retry;
    s = sample(Supply::Battery, 300);
    bool claimed = retry.step(s) == Action::Lock;
    s.session = Session::Locked;
    s.uiClaimed = true;
    s.nowMs += 200;
    bool confirmed = retry.step(s) == Action::None && retry.state == State::OFF_PENDING;
    s.nowMs += 200;
    bool submitted = retry.step(s) == Action::Submit;
    const Request first = retry.pending;
    s.uiClaimed = false;
    s.nowMs += 2000;
    bool expired = validate(s.hw, first, s.nowMs) == Reject::Expired;
    s.hw.dp = true;
    bool blocked = retry.step(s) == Action::None;
    s.hw.dp = false;
    s.nowMs += 2000;
    check(36, claimed && confirmed && submitted && expired && blocked &&
              retry.step(s) == Action::Submit && retry.pending.seq > first.seq &&
              validate(s.hw, retry.pending, s.nowMs) == Reject::None, "fresh retry after expired submit and DP busy");
    bool guarded = true;
    for (auto session : {Session::Unknown, Session::Other, Session::Transition}) {
        s.session = session;
        guarded &= Policy{}.step(s) == Action::None;
    }
    s.session = Session::Locked;
    s.clear = false;
    guarded &= Policy{}.step(s) == Action::None;
    s.clear = true;
    s.hw.camera = true;
    guarded &= Policy{}.step(s) == Action::None;
    s.hw.camera = false;
    s.hw.modeToken = 1;
    check(37, guarded && Policy{}.step(s) == Action::WouldOff, "locked and ambiguous session guards");
    s = sample(Supply::Battery, 300);
    auto interval = [&](bool confirming, uint32_t delay, uint32_t leeway) {
        const auto poll = nextPoll(confirming, s);
        return poll.delayMs == delay && poll.leewayMs == leeway;
    };
    check(38, interval(true, 200, 10) && interval(false, 2000, 200), "confirm vs due retry");
    s.hw.screenOff = true;
    s.timeout = 0; // monitor skips PM queries when the panel is off
    check(39, interval(false, 30000, 2000), "deep sleep");
    s.hw.screenOff = false;
    bool backoff = interval(false, 60000, 5000);
    s = sample(Supply::Battery, 299);
    s.hw.modeToken = 0;
    check(40, backoff && interval(false, 60000, 5000), "never and disabled");
    s = sample(Supply::Battery, 299);
    bool adaptive = interval(false, 1000, 100);
    s.hw.wakeAge = 297;
    adaptive &= interval(false, 1500, 150);
    s.hw.inputAge = 284;
    adaptive &= interval(false, 8000, 800);
    s.hidIdle = 120;
    adaptive &= interval(false, 15000, 1500);
    s.timeout = UINT64_MAX;
    check(41, adaptive && interval(false, 15000, 1500), "half remaining including wake and input ages");

    const AwakeJob absent{JobState::Absent, {}}, verified{JobState::Verified, awake};
    DisplayAssertions unloaded{absent};
    check(42, absent.matches(absent) && unloaded.clear(), "unloaded, no assertions");
    unloaded.add(310, 255, display);
    check(43, !unloaded.clear(), "unloaded, no exemption even for former job PID");
    DisplayAssertions loaded{verified};
    bool required = !loaded.clear();
    loaded.add(310, 255, display);
    bool exempted = loaded.clear();
    loaded.add(747, 255, display);
    check(44, required && exempted && !loaded.clear() && verified.matches(verified) &&
              !verified.matches(absent) && !absent.matches(verified) &&
              !verified.matches({JobState::Verified, {310, 999}}) &&
              !DisplayAssertions{}.clear(), "verified -d required, stable job, no other blockers");
    check(45, !cameraBusy(-2) && cameraBusy(0) && cameraBusy(1) &&
              cameraBusy(-1) && cameraBusy(-3), "only a stopped camera permits idle sleep");
    Hardware cover = hw;
    cover.activity = activityToken(123, true, false);
    Request beforeCover = request;
    beforeCover.activity = cover.activity;
    const bool open = validate(cover, beforeCover, 900001) == Reject::None;
    cover.activity = activityToken(123, true, true);
    check(46, open && validate(cover, beforeCover, 900001) == Reject::Input &&
              activityToken(123, false, true) == activityToken(123, false, false) &&
              activityToken(124, true, true) != cover.activity,
              "Hall edges and input invalidate requests, disabled cover does not");

    // A failed sysctl may leave partial data and a shortened length.
    constexpr char status[] = "enable=2 screenOff=0 epoch=7 lastWakeAge=900 dpActive=0 camActive=0 "
                              "lpm=0 inputBusy=0 activity=123 modeToken=6 inputAge=900";
    auto readStatus = [&](int first, int second, bool malformed, int expectedCalls) {
        int calls = 0, delays = 0;
        Hardware result{};
        result.epoch = 99;
        auto read = [&](char *buf, size_t *len) {
            int err = ++calls == 1 ? first : second;
            if (*len < sizeof(status) || buf[0] != 0) return ENOMEM;
            if (err) {
                buf[0] = 'x';
                *len = 1;
                return err;
            }
            memcpy(buf, status, sizeof(status));
            *len = sizeof(status) - (malformed ? 1 : 0);
            return 0;
        };
        bool ok = readHardwareWith(result, read, [&] { ++delays; });
        const bool expected = !(first == EBUSY ? second : first) && !malformed;
        if (calls != expectedCalls || delays != expectedCalls - 1 || ok != expected) return false;
        if (!ok) return result.epoch == 99;
        Policy pending;
        auto v = sample(Supply::Battery, 300);
        if (pending.step(v) != Action::Lock) return false;
        v.nowMs += 200;
        v.hw = result;
        return pending.step(v) == Action::None && pending.state == State::LOCK_PENDING;
    };
    check(47, readStatus(0, 0, false, 1), "no delay on first success");
    check(48, readStatus(EBUSY, 0, false, 2), "fresh retry preserves pending lock");
    check(49, readStatus(EBUSY, EBUSY, false, 2), "persistent busy stops after one retry");
    check(50, readStatus(EIO, 0, false, 1), "no retry on other errors");
    check(51, readStatus(EBUSY, 0, true, 2), "reject unterminated retry without publishing it");
    printf("idle_display_host_test: %d/51 passed\n", 51 - failures);
    const int macFailures = mac::run();
    printf("mac_display_host_test: %s\n", macFailures ? "FAILED" : "all passed");
    return failures || macFailures ? 1 : 0;
}

} // namespace idle_display_tests
