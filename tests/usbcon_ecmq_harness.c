// SPDX-License-Identifier: BSD-2-Clause-Patent
/*
 * Host harness for the CDC-ECM queue of sm8845_usbcon.c (kern.opd2515.usbnet_depth).
 * tests/test_unixnu_kernel_patches.py puts bsd/dev/sm8845_usbcon.c together from the patch series and cuts out of it
 * the TRB and command definitions, the DMA layout with the endpoint numbers, rings and queue state (at the DEFINES
 * marker), and xfer_start()/xfer_end(), unconfigure(), the queue functions, bulk_complete(), the network part of
 * pump() and the en1 ring API (at the SOURCE and NET_PUMP markers).
 *
 * The controller model follows the DWC3 TRB fields as Linux drivers/usb/dwc3/core.h names them: HWO (the core
 * owns the TRB, cleared when it retires it), LST (last TRB of the transfer), CSP (an OUT short packet retires the
 * TRB and the core goes on with the next one; without CSP it ends the transfer), BUFSIZ (bytes left in the buffer
 * after the core retired the TRB). XferComplete carries DEPEVT_STATUS_LST when the core retired a TRB with LST and
 * DEPEVT_STATUS_SHORT when a short packet ended the transfer (core.h, struct dwc3_event_depevt, status bits 15:12).
 * With ForceRM, End Transfer leaves the TRB the core works on owned by the core. The host follows the frame rule of
 * CDC ECM 1.2, 3.3.1: a frame ends with a short packet, with a zero-length packet after a frame of a multiple of
 * wMaxPacketSize (512 B at high speed).
 *
 * Not modelled: cache maintenance and memory ordering (dma_sync() and ecmq_sync() do nothing here, the atomics are
 * plain loads and stores, everything runs on one thread).
 */
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define os_atomic_load(p, order) (*(p))
#define os_atomic_store(p, v, order) (*(p) = (v))
#define os_atomic_inc(p, order) (++*(p))

/* @DEFINES@ */

#define DEPEVT_STATUS_SHORT (1u << 1)
enum { S_OFF = 0, S_UP, S_RUN };
#define MPS           512u
#define DALEPENA      0xc720u
#define DWC(r)        (r)

static struct {
	uint32_t state;
	uint8_t configured, high_speed, ecm_enabled, ecm_alt, ecm_notify_step;
	uint8_t *dma;
	uint64_t dma_pa;
	uint32_t line;
	struct { uint8_t busy, res, zlp; uint32_t posted; uint64_t since; } ep[NPHYS];
	uint32_t stale, cmd_errors;
	uint64_t in_bytes, out_bytes;
} u;

static uint64_t clock_us;
static int notes;
static uint64_t now_us(void) { return clock_us; }
static void dsb(void) {}
static void dma_sync(uint32_t off, uint32_t len) { (void)off; (void)len; }
#define ecmq_sync(off, len) ((void)(off), (void)(len))
static void monitor_byte(uint8_t c) { (void)c; }
static void note(const char *fmt, ...) { (void)fmt; notes++; }
static void wr(uint32_t reg, uint32_t v) { (void)reg; (void)v; }
static bool cmd(uint32_t phys, uint32_t command, uint32_t p0, uint32_t p1, uint32_t p2, uint32_t *result);

/* ---- the code under test ---- */
/* @SOURCE@ */

/* ---- the controller ---- */
#define EV(phys, status) ((phys) | ((status) << 8))
static struct {
	bool active;
	uint64_t trb;      /* the TRB the core works on */
	uint32_t filled;   /* OUT: bytes already in it */
} sim[NPHYS];
static bool sim_no_csp;          /* a core that ends an OUT transfer at every short packet */
static bool sim_drop_out_event;  /* the next XferComplete of bulk OUT gets lost */
static uint32_t sim_fail_start[NPHYS]; /* Start Transfers the core refuses next */
static uint32_t sim_out_cut;     /* OUT frames an End Transfer cut while the host was sending them */
static uint32_t events[8192], nev;
static uint32_t trb_errors, cut_frames, ends;
static uint32_t end_window;      /* OUT frames the host completes while an End Transfer runs */
static uint32_t in_end_window;   /* IN frames the host reads while an End Transfer runs */
static uint32_t host_pkts;       /* IN packets the host reads per round, 0 for any number */
static uint8_t in_frame[ECM_FRAME_CAP + 512];
static uint32_t in_got, in_off;  /* IN: bytes of the frame the host is reading, bytes of the current TRB sent */
static void sim_end_window(void);
static void sim_in_end_window(void);

static bool
cmd(uint32_t phys, uint32_t command, uint32_t p0, uint32_t p1, uint32_t p2, uint32_t *result)
{
	(void)p2;
	if ((command & 0xfu) == C_START) {
		if (sim_fail_start[phys] != 0) {
			sim_fail_start[phys]--;
			u.cmd_errors++;
			return false;
		}
		if (sim[phys].active) {
			u.cmd_errors++;
			return false;
		}
		sim[phys].active = true;
		sim[phys].trb = ((uint64_t)p0 << 32) | p1;
		sim[phys].filled = 0;
		if (result != NULL) {
			*result = (phys + 1u) << 16;
		}
	} else if ((command & 0xfu) == C_END) {
		ends++;
		if (phys == P_ECM_OUT) {
			sim_end_window();
			if (sim[P_ECM_OUT].active && sim[P_ECM_OUT].filled != 0) {
				sim_out_cut++;
			}
			sim[P_ECM_OUT].filled = 0;
		} else if (phys == P_ECM_IN) {
			sim_in_end_window();
			if (in_got != 0) {
				cut_frames++; /* the host had part of a frame */
			}
			in_got = in_off = 0;
		}
		sim[phys].active = false;
	}
	return true;
}

static volatile uint32_t *
sim_trb(uint32_t phys)
{
	return (volatile uint32_t *)(uintptr_t)sim[phys].trb;
}

static uint8_t *
sim_buf(volatile uint32_t *t)
{
	return (uint8_t *)(uintptr_t)(((uint64_t)t[1] << 32) | t[0]);
}

static void
sim_retire(uint32_t phys, uint32_t left, bool short_pkt)
{
	volatile uint32_t *t = sim_trb(phys);
	uint32_t ctl = t[3];
	t[2] = (t[2] & ~0xffffffu) | left;
	t[3] = ctl & ~TRB_HWO;
	if ((ctl & TRB_LST) || (short_pkt && (!(ctl & TRB_CSP) || sim_no_csp))) {
		uint32_t status = ((ctl & TRB_LST) ? DEPEVT_STATUS_LST : 0u) | (short_pkt ? DEPEVT_STATUS_SHORT : 0u);
		sim[phys].active = false;
		if (phys == P_ECM_OUT && sim_drop_out_event) {
			sim_drop_out_event = false;
		} else {
			events[nev++] = EV(phys, status); /* XferComplete */
		}
	} else {
		sim[phys].trb += 16u;
	}
}

/*
 * The host reads bulk IN until a frame is complete: its length; -1 for a NAK, -4 when the packets it reads in this
 * round are used up (the frame goes on in the next round), -2 or -3 for a broken transfer.
 */
static int
host_in_frame(uint8_t *out, uint32_t cap, uint32_t *budget)
{
	for (;;) {
		if (!sim[P_ECM_IN].active) {
			return -1;
		}
		volatile uint32_t *t = sim_trb(P_ECM_IN);
		if (!(t[3] & TRB_HWO)) {
			trb_errors++;
			sim[P_ECM_IN].active = false;
			return -2;
		}
		uint32_t len = t[2] & 0xffffffu;
		for (;;) {
			if (budget != NULL && *budget == 0) {
				return -4;
			}
			uint32_t pk = len - in_off < MPS ? len - in_off : MPS;
			if (in_got + pk > cap) {
				return -3;
			}
			memcpy(in_frame + in_got, sim_buf(t) + in_off, pk);
			in_got += pk;
			in_off += pk;
			if (budget != NULL) {
				(*budget)--;
			}
			if (in_off >= len) {
				break;
			}
		}
		bool shortp = (len % MPS) != 0 || len == 0;
		in_off = 0;
		sim_retire(P_ECM_IN, 0, false);
		if (shortp) {
			int got = (int)in_got;
			memcpy(out, in_frame, in_got);
			in_got = 0;
			return got;
		}
	}
}

/*
 * The host sends the packets of a frame from *off on bulk OUT, at most max_pkts of them (0 for all); a NAK stops it
 * and it goes on from there later, into whatever transfer the device posts next. True when the frame is through.
 */
static bool
host_out_send(const uint8_t *f, uint32_t len, uint32_t *off, uint32_t max_pkts)
{
	for (uint32_t k = 0; max_pkts == 0 || k < max_pkts; k++) {
		if (!sim[P_ECM_OUT].active || !(sim_trb(P_ECM_OUT)[3] & TRB_HWO)) {
			return false;
		}
		volatile uint32_t *t = sim_trb(P_ECM_OUT);
		uint32_t pk = len - *off < MPS ? len - *off : MPS;
		uint32_t size = t[2] & 0xffffffu;
		if (sim[P_ECM_OUT].filled + pk > size) {
			trb_errors++;
			return true;
		}
		memcpy(sim_buf(t) + sim[P_ECM_OUT].filled, f + *off, pk);
		sim[P_ECM_OUT].filled += pk;
		*off += pk;
		if (pk < MPS) {
			uint32_t left = size - sim[P_ECM_OUT].filled;
			sim[P_ECM_OUT].filled = 0;
			sim_retire(P_ECM_OUT, left, true);
			return true;
		}
		if (sim[P_ECM_OUT].filled == size) {
			sim[P_ECM_OUT].filled = 0;
			sim_retire(P_ECM_OUT, 0, false);
		}
	}
	return false;
}

/* The host sends one whole frame on bulk OUT: false for a NAK of its first packet. */
static bool
host_out_frame(const uint8_t *f, uint32_t len)
{
	uint32_t off = 0;
	if (!host_out_send(f, len, &off, 0) && off != 0) {
		cut_frames++; /* the transfer went away in the middle of the frame */
	}
	return off != 0;
}

/* ---- the driver around it ---- */
static uint32_t
pump_ecm(void)
{
	uint32_t n = 0, mps = MPS;
	if (1) {
		/* @NET_PUMP@ */
	return n;
}

static void
round_once(void)
{
	uint32_t k = nev;
	nev = 0;
	for (uint32_t i = 0; i < k; i++) {
		bulk_complete(events[i] & 0xffu, events[i] >> 8);
	}
	(void)pump_ecm();
	clock_us += 1000u;
}

/* A bus reset and a new enumeration: unconfigure() as the reset and SET_CONFIGURATION run it, then the host is back. */
static void
reenumerate(void)
{
	unconfigure();
	memset(sim, 0, sizeof(sim));
	nev = 0;
	u.configured = 1;
	u.ecm_alt = 1;
}

/* Frame i: a length out of a list that has every case of the short packet rule, and bytes made of i. */
static const uint32_t kLens[] = { 14, 60, 511, 512, 513, 1023, 1024, 1025, 1514, 1536, 64, 1500 };
static uint32_t
frame_len(uint32_t i)
{
	return kLens[i % (sizeof(kLens) / sizeof(kLens[0]))];
}

static void
frame_fill(uint32_t i, uint8_t *b)
{
	uint32_t len = frame_len(i);
	for (uint32_t k = 0; k < len; k++) {
		b[k] = (uint8_t)(i * 131u + k * 7u + (k >> 8));
	}
	b[0] = (uint8_t)i;
	b[1] = (uint8_t)(i >> 8);
}

static bool
frame_is(uint32_t i, const uint8_t *b, uint32_t len)
{
	uint8_t want[ECM_FRAME_CAP];
	if (len != frame_len(i)) {
		return false;
	}
	frame_fill(i, want);
	return memcmp(want, b, len) == 0;
}

struct traffic {
	uint32_t total;            /* frames each way */
	uint32_t tx_next, tx_seen; /* pad to Mac: queued, read by the host */
	uint32_t rx_next, rx_seen; /* Mac to pad: sent by the host, taken by en1 */
	uint32_t take_per_round;   /* en1 frames per round, 0 for all */
	uint32_t read_per_round;   /* frames the host reads per round, 0 for all */
	bool host_reads;
	uint32_t bad;
	uint64_t refused;          /* sends refused by a full ring: ENOBUFS, the stack sends them again */
};

static void
host_got(struct traffic *tr, const uint8_t *b, int len)
{
	if (len < 0 || !frame_is(tr->tx_seen, b, (uint32_t)len)) {
		tr->bad++;
	}
	tr->tx_seen++;
}

static void
traffic_round(struct traffic *tr)
{
	uint8_t b[ECM_FRAME_CAP + 512];
	while (tr->tx_next < tr->total) { /* en1 sends until the ring is full, as outputPacket() does */
		frame_fill(tr->tx_next, b);
		if (!sm8845_usbnet_tx(b, frame_len(tr->tx_next))) {
			tr->refused++;
			break;
		}
		tr->tx_next++;
	}
	uint32_t budget = host_pkts, frames = 0;
	while (tr->host_reads && (tr->read_per_round == 0 || frames < tr->read_per_round)) {
		int len = host_in_frame(b, sizeof(b), host_pkts != 0 ? &budget : NULL);
		if (len == -1 || len == -4) {
			break;
		}
		host_got(tr, b, len);
		if (len < 0) {
			break;
		}
		frames++;
	}
	while (tr->rx_next < tr->total) {
		frame_fill(tr->rx_next, b);
		if (!host_out_frame(b, frame_len(tr->rx_next))) {
			break;
		}
		tr->rx_next++;
	}
	round_once();
	for (uint32_t k = 0; tr->take_per_round == 0 || k < tr->take_per_round; k++) {
		uint32_t len = sm8845_usbnet_rx(b, ECM_FRAME_CAP);
		if (len == 0) {
			break;
		}
		if (!frame_is(tr->rx_seen, b, len)) {
			tr->bad++;
		}
		tr->rx_seen++;
	}
}

static struct traffic *end_tr, *in_end_tr;

/* With end_window set, the host goes on sending into the OUT transfer until End Transfer has taken effect. */
static void
sim_end_window(void)
{
	uint8_t b[ECM_FRAME_CAP];
	for (uint32_t k = 0; end_tr != NULL && k < end_window && end_tr->rx_next < end_tr->total; k++) {
		frame_fill(end_tr->rx_next, b);
		if (!host_out_frame(b, frame_len(end_tr->rx_next))) {
			break;
		}
		end_tr->rx_next++;
	}
}

/* With in_end_window set, the host goes on reading the IN transfer until End Transfer has taken effect. */
static void
sim_in_end_window(void)
{
	uint8_t b[ECM_FRAME_CAP + 512];
	for (uint32_t k = 0; in_end_tr != NULL && k < in_end_window; k++) {
		int len = host_in_frame(b, sizeof(b), NULL);
		if (len == -1) {
			break;
		}
		host_got(in_end_tr, b, len);
		if (len < 0) {
			break;
		}
	}
}

static bool
traffic_done(const struct traffic *tr)
{
	return tr->tx_seen >= tr->total && tr->rx_seen >= tr->total;
}

static uint8_t dma_area[DMA_BYTES] __attribute__((aligned(4096)));
static uint8_t q_area[ECMQ_BYTES] __attribute__((aligned(4096)));
static struct ecm_slot tx_slots[ECM_RING_SLOTS], rx_slots[ECM_RING_SLOTS];
static int failed;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); failed = 1; } } while (0)

static void
reset_all(void)
{
	memset(&u, 0, sizeof(u));
	memset(sim, 0, sizeof(sim));
	memset(&ecmq, 0, sizeof(ecmq));
	ecmq.depth = 1u;
	ecmq.va = q_area;
	ecmq.pa = (uint64_t)(uintptr_t)q_area;
	u.dma = dma_area;
	u.dma_pa = (uint64_t)(uintptr_t)dma_area;
	u.state = S_RUN;
	u.configured = u.high_speed = u.ecm_enabled = u.ecm_alt = 1;
	u.line = 64;
	ecm_tx_ring = tx_slots;
	ecm_rx_ring = rx_slots;
	ecm_tx_head = ecm_tx_tail = ecm_rx_head = ecm_rx_tail = 0;
	ecm_tx_ok = ecm_tx_drop = ecm_tx_bytes = ecm_rx_ok = ecm_rx_drop = ecm_rx_bytes = 0;
	sim_no_csp = sim_drop_out_event = false;
	memset(sim_fail_start, 0, sizeof(sim_fail_start));
	nev = trb_errors = cut_frames = ends = sim_out_cut = 0;
	end_tr = in_end_tr = NULL;
	end_window = in_end_window = host_pkts = 0;
	in_got = in_off = 0;
	clock_us = 1000000u;
}

static uint32_t
run_traffic(struct traffic *tr, uint32_t max_rounds)
{
	uint32_t r = 0;
	while (!traffic_done(tr) && r < max_rounds) {
		traffic_round(tr);
		r++;
	}
	return r;
}

int
main(void)
{
	/* 1. Depth 1: one frame each way per round, 32 places in the send ring. */
	reset_all();
	CHECK(sm8845_usbnet_get_depth() == 1u);
	{
		struct traffic tr = { .total = 40, .host_reads = true };
		uint32_t rounds = run_traffic(&tr, 1000);
		CHECK(traffic_done(&tr) && tr.bad == 0);
		CHECK(rounds >= 40u && rounds <= 42u);
		CHECK(ecm_tx_drop == tr.refused && ecm_rx_drop == 0 && ecmq.in_lists == 0 && ecmq.out_lists == 0);
		uint8_t b[64] = { 0 };
		uint32_t ok = 0;
		uint64_t drop0 = ecm_tx_drop;
		for (int i = 0; i < 40; i++) {
			ok += (uint32_t)sm8845_usbnet_tx(b, 60);
		}
		CHECK(ok == 32u && ecm_tx_drop - drop0 == 8u);
	}

	/* 2. Depth 32: both ways at once, 32 frames per round, every frame whole and in order. */
	reset_all();
	CHECK(sm8845_usbnet_set_depth(32) == 0 && sm8845_usbnet_get_depth() == 32u);
	{
		struct traffic tr = { .total = 3000, .host_reads = true };
		uint32_t rounds = run_traffic(&tr, 10000);
		CHECK(traffic_done(&tr) && tr.bad == 0);
		CHECK(rounds <= 3000u / 32u + 4u);
		CHECK(ecm_tx_drop == tr.refused && ecm_rx_drop == 0 && ecmq.rx_full == 0 && ecmq.bad_len == 0);
		CHECK(ecmq.early == 0 && ecmq.timeouts == 0 && ecmq.fallbacks == 0 && u.cmd_errors == 0 && ecmq.lost == 0);
		CHECK(trb_errors == 0 && cut_frames == 0);
		CHECK(ecmq.out_frames == 3000u && ecmq.in_frames_sent == 3000u && ecm_tx_ok == 3000u);
		printf("depth 32: 3000 frames each way in %u rounds\n", rounds);
	}

	/* 3. Depth 32 with a host that reads 7 packets per round: frames go out across rounds, none is cut. */
	reset_all();
	CHECK(sm8845_usbnet_set_depth(32) == 0);
	host_pkts = 7;
	{
		struct traffic tr = { .total = 600, .host_reads = true };
		uint32_t rounds = run_traffic(&tr, 20000);
		CHECK(traffic_done(&tr) && tr.bad == 0 && rounds < 20000u);
		CHECK(cut_frames == 0 && trb_errors == 0 && ecmq.early == 0 && ecmq.timeouts == 0 && ends == 0);
	}

	/* 4. en1 takes 5 frames per round: the host waits (NAK), nothing is dropped, the ring never overflows. */
	reset_all();
	CHECK(sm8845_usbnet_set_depth(32) == 0);
	{
		struct traffic tr = { .total = 1000, .host_reads = true, .take_per_round = 5 };
		uint32_t rounds = run_traffic(&tr, 10000);
		CHECK(traffic_done(&tr) && tr.bad == 0);
		CHECK(rounds >= 1000u / 5u && rounds <= 1000u / 5u + 30u);
		CHECK(ecm_rx_drop == 0 && ecmq.rx_full == 0 && trb_errors == 0 && cut_frames == 0);
	}

	/* 5. Switching back and forth under traffic: no frame lost, doubled or cut, no list taken as ended early. */
	reset_all();
	host_pkts = 9;
	{
		static const uint32_t kDepths[] = { 32, 1, 8, 1, 2, 32, 1, 17, 32, 1 };
		struct traffic tr = { .total = 1500, .host_reads = true };
		end_tr = &tr;
		end_window = 1;
		uint32_t r = 0;
		while (!traffic_done(&tr) && r < 40000u) {
			if (r % 7u == 0) {
				CHECK(sm8845_usbnet_set_depth(kDepths[(r / 7u) % 10u]) == 0);
			}
			traffic_round(&tr);
			r++;
		}
		CHECK(traffic_done(&tr) && tr.bad == 0);
		CHECK(ecm_tx_drop == tr.refused && ecm_rx_drop == 0 && u.cmd_errors == 0 && trb_errors == 0 && cut_frames == 0);
		CHECK(ecmq.fallbacks == 0 && ecmq.early == 0);
	}

	/* 6. The late XferComplete of the single TRB after a switch to the queue is stale: the new list runs on. */
	reset_all();
	{
		struct traffic tr = { .total = 600, .host_reads = true };
		for (int i = 0; i < 5; i++) {
			traffic_round(&tr);
		}
		CHECK(sm8845_usbnet_set_depth(32) == 0);
		traffic_round(&tr);
		CHECK(u.ep[P_ECM_OUT].busy && ecmq.out_q && ecmq.out_seen == 0);
		uint32_t ends0 = ends, stale0 = u.stale;
		events[nev++] = EV(P_ECM_OUT, DEPEVT_STATUS_LST); /* the host has sent nothing into this list yet */
		round_once();
		CHECK(ends == ends0 && u.stale == stale0 + 1u && u.ep[P_ECM_OUT].busy && ecmq.out_q && ecmq.early == 0);
		uint32_t rounds = run_traffic(&tr, 5000);
		CHECK(traffic_done(&tr) && tr.bad == 0 && rounds < 600u);
		CHECK(ecmq.fallbacks == 0 && ecmq_depth_now() == 32u);
		CHECK(ecm_rx_drop == 0 && u.cmd_errors == 0);
	}

	/* 7. A core that ends OUT lists at every short packet: three such lists turn the queue off, traffic goes on. */
	reset_all();
	sim_no_csp = true;
	CHECK(sm8845_usbnet_set_depth(32) == 0);
	{
		struct traffic tr = { .total = 300, .host_reads = true };
		uint32_t rounds = run_traffic(&tr, 5000);
		CHECK(traffic_done(&tr) && tr.bad == 0);
		CHECK(rounds >= 300u);
		CHECK(ecmq.fallbacks == 1u && ecmq_depth_now() == 1u && ecmq.early == ECMQ_ROW_LIMIT);
		CHECK(ecmq.why != NULL && strcmp(ecmq.why, "OUT lists end early") == 0);
		CHECK(ecm_rx_drop == 0 && cut_frames == 0 && notes > 0);
		CHECK(sm8845_usbnet_get_depth() == 32u); /* the sysctl reads the depth asked for, which is kept */
	}

	/* 8. A host that reads nothing for 2.4 s (asleep, link down, driver gone): the lists time out, the queue stays on. */
	reset_all();
	CHECK(sm8845_usbnet_set_depth(32) == 0);
	{
		struct traffic tr = { .total = 800, .host_reads = false };
		for (int i = 0; i < 4; i++) {
			traffic_round(&tr);
			clock_us += 600000u;
		}
		traffic_round(&tr);
		CHECK(ecmq.timeouts == 4u && ecmq.in_row == 0 && ecmq.fallbacks == 0 && ecmq_depth_now() == 32u);
		CHECK(ecm_tx_drop - tr.refused == 4u * 32u && ecmq.in_frames_sent == 0 && ecm_tx_ok == 0);
	}
	{
		/* The host reads again, without a new enumeration: lists of 32 at once. */
		xfer_end(P_ECM_IN);
		ecm_tx_tail = ecm_tx_head;
		uint64_t lists0 = ecmq.in_lists;
		struct traffic tr = { .total = 640, .host_reads = true };
		uint32_t rounds = run_traffic(&tr, 5000);
		CHECK(traffic_done(&tr) && tr.bad == 0 && rounds < 100u && ecmq.in_lists - lists0 <= 21u);
	}

	/* 9. A host that reads 5 frames of each list and then stops: three such lists turn the queue off. Only the frames
	 * that did not go out count as dropped. A new enumeration, or a write of the depth, turns it on again. */
	reset_all();
	CHECK(sm8845_usbnet_set_depth(32) == 0);
	{
		struct traffic tr = { .total = 2000, .host_reads = true, .read_per_round = 5 };
		for (int i = 0; i < 3; i++) {
			traffic_round(&tr);
			clock_us += 600000u;
		}
		traffic_round(&tr);
		CHECK(ecmq.timeouts == ECMQ_ROW_LIMIT && ecmq.fallbacks == 1u && ecmq_depth_now() == 1u);
		CHECK(strcmp(ecmq.why, "IN lists time out") == 0);
		CHECK(ecm_tx_drop - tr.refused == 3u * (32u - 5u) && ecmq.in_frames_sent == 3u * 5u);
		CHECK(ecm_tx_ok == 3u * 5u + 1u); /* the frame of the single TRB counts when it is posted */
		CHECK(u.ep[P_ECM_IN].busy && !ecmq.in_q); /* the next frame went out the old way */
		reenumerate();
		CHECK(ecmq_depth_now() == 32u && ecmq.in_row == 0);
		round_once();
		CHECK(u.ep[P_ECM_IN].busy && ecmq.in_q && u.ep[P_ECM_OUT].busy && ecmq.out_q && u.cmd_errors == 0);
		ecmq_fallback("test");
		CHECK(ecmq_depth_now() == 1u && ecmq.fallbacks == 2u);
		CHECK(sm8845_usbnet_set_depth(32) == 0 && ecmq_depth_now() == 32u);
		ecmq.in_row = 2;
		round_once();
		CHECK(ecmq.in_row == 0); /* a write of the depth starts the count again */
	}

	/* 10. An IN list times out but goes out whole while End Transfer runs; its XferComplete comes after the next list
	 * is posted and is stale: nothing dropped, nothing counted, the next list is not cut. */
	reset_all();
	CHECK(sm8845_usbnet_set_depth(32) == 0);
	host_pkts = 5;
	{
		struct traffic tr = { .total = 400, .host_reads = false };
		traffic_round(&tr);
		CHECK(u.ep[P_ECM_IN].busy && ecmq.in_q && ecmq.in_frames == 32u);
		clock_us += 600000u;
		in_end_tr = &tr;
		in_end_window = 32;
		round_once(); /* timeout, End Transfer (the host reads the list), next list, then the event */
		in_end_tr = NULL;
		CHECK(tr.tx_seen == 32u && nev == 1u && u.ep[P_ECM_IN].busy && ecmq.in_q);
		tr.host_reads = true;
		uint32_t ends0 = ends;
		traffic_round(&tr); /* the host is in the middle of a frame of the new list when the event comes */
		CHECK(ends == ends0 && ecmq.early == 0 && ecmq.in_row == 0 && ecmq.timeouts == 0);
		uint32_t rounds = run_traffic(&tr, 20000);
		CHECK(traffic_done(&tr) && tr.bad == 0 && rounds < 20000u);
		CHECK(ecm_tx_drop == tr.refused && cut_frames == 0 && ecmq.in_frames_sent == 400u && ecm_tx_ok == 400u);
	}

	/* 11. A bus reset in the middle of a list; the late events of the ended lists are stale. */
	reset_all();
	CHECK(sm8845_usbnet_set_depth(32) == 0);
	{
		struct traffic tr = { .total = 400, .host_reads = true };
		for (int i = 0; i < 3; i++) {
			traffic_round(&tr);
		}
		reenumerate();
		events[nev++] = EV(P_ECM_IN, DEPEVT_STATUS_LST);
		events[nev++] = EV(P_ECM_OUT, DEPEVT_STATUS_LST);
		round_once();
		round_once();
		CHECK(u.ep[P_ECM_OUT].busy && sim[P_ECM_OUT].active && ecmq.out_q && u.cmd_errors == 0 && ecmq.early == 0);
	}

	/* 12. With the host silent on OUT, a switch takes effect in the next round: depth 1 is the old single TRB again. */
	reset_all();
	CHECK(sm8845_usbnet_set_depth(32) == 0);
	round_once();
	CHECK(u.ep[P_ECM_OUT].busy && ecmq.out_q && ecmq.out_n == 32u);
	CHECK(sm8845_usbnet_set_depth(1) == 0);
	round_once();
	CHECK(u.ep[P_ECM_OUT].busy && !ecmq.out_q && sim_trb(P_ECM_OUT) == (volatile uint32_t *)(void *)(u.dma + TRB_OFF(P_ECM_OUT)));
	CHECK(sm8845_usbnet_set_depth(16) == 0);
	round_once();
	CHECK(u.ep[P_ECM_OUT].busy && ecmq.out_q && ecmq.out_n == 16u && u.cmd_errors == 0);

	/* 13. The switch takes 1 to 32 only, and a queue without its DMA area stays off. */
	reset_all();
	CHECK(sm8845_usbnet_set_depth(0) == EINVAL && sm8845_usbnet_set_depth(33) == EINVAL);
	CHECK(sm8845_usbnet_set_depth(1) == 0 && sm8845_usbnet_set_depth(32) == 0);
	ecmq.va = NULL;
	CHECK(sm8845_usbnet_get_depth() == 1u && sm8845_usbnet_set_depth(2) == ENODEV && sm8845_usbnet_set_depth(1) == 0);
	u.ecm_enabled = 0;
	ecmq.va = q_area;
	CHECK(sm8845_usbnet_set_depth(2) == ENODEV);

	/* 14. Frames the host completes while End Transfer runs reach en1: a list ended at a switch, a list the core reports
	 * as ended without LST, the single TRB ended at a switch to the queue (its XferComplete is then stale). */
	for (int c = 0; c < 3; c++) {
		reset_all();
		struct traffic tr = { .total = 400, .host_reads = true };
		CHECK(sm8845_usbnet_set_depth(c == 2 ? 1u : 32u) == 0);
		for (int i = 0; i < 3; i++) {
			traffic_round(&tr);
		}
		CHECK(u.ep[P_ECM_OUT].busy && (ecmq.out_q != 0) == (c != 2));
		end_tr = &tr;
		end_window = c == 2 ? 1u : 5u;
		uint32_t sent = tr.rx_next;
		if (c == 1) {
			events[nev++] = EV(P_ECM_OUT, 0u);
		} else {
			CHECK(sm8845_usbnet_set_depth(c == 0 ? 1u : 32u) == 0);
		}
		round_once();
		CHECK(tr.rx_next == sent + end_window);
		end_tr = NULL;
		uint32_t rounds = run_traffic(&tr, 5000);
		CHECK(traffic_done(&tr) && tr.bad == 0 && rounds < 1000u);
		CHECK(ecm_rx_drop == 0 && u.cmd_errors == 0 && trb_errors == 0 && cut_frames == 0);
		CHECK(ecmq.early == (c == 1 ? 1u : 0u) && ecmq.fallbacks == 0);
	}

	/* 15. Three switches to the queue in a row, each with a frame landing during End Transfer: the queue stays on. */
	reset_all();
	{
		struct traffic tr = { .total = 4000, .host_reads = true };
		for (int rep = 0; rep < 3; rep++) {
			CHECK(sm8845_usbnet_set_depth(1) == 0);
			for (int i = 0; i < 3; i++) {
				traffic_round(&tr);
			}
			uint32_t total = tr.total;
			tr.total = tr.rx_next; /* the host pauses: the single TRB waits */
			round_once();
			tr.total = total;
			end_tr = &tr;
			end_window = 1;
			CHECK(sm8845_usbnet_set_depth(32) == 0);
			round_once();
			end_tr = NULL;
			round_once();
		}
		CHECK(ecmq.early == 0 && ecmq.fallbacks == 0 && ecmq_depth_now() == 32u);
		uint32_t rounds = run_traffic(&tr, 5000);
		CHECK(traffic_done(&tr) && tr.bad == 0 && rounds < 5000u && ecm_rx_drop == 0);
	}

	/* 16. The XferComplete of a full OUT list gets lost: after ECMQ_LOST_US the list is ended and the next one posted. */
	reset_all();
	CHECK(sm8845_usbnet_set_depth(32) == 0);
	{
		struct traffic tr = { .total = 500, .host_reads = true };
		sim_drop_out_event = true;
		uint32_t rounds = run_traffic(&tr, 5000);
		CHECK(!sim_drop_out_event && traffic_done(&tr) && tr.bad == 0 && rounds < 400u);
		CHECK(ecmq.lost == 1u && ecm_rx_drop == 0 && u.cmd_errors == 0 && ecmq.early == 0);
	}

	/* 17. A depth written just before the third early end in a row: the write wins, the queue stays on. */
	reset_all();
	sim_no_csp = true;
	CHECK(sm8845_usbnet_set_depth(32) == 0);
	{
		struct traffic tr = { .total = 300, .host_reads = true };
		while (ecmq.early < 2u) {
			traffic_round(&tr);
		}
		CHECK(ecmq.out_row == 2u);
		CHECK(sm8845_usbnet_set_depth(32) == 0);
		uint64_t e0 = ecmq.early;
		while (ecmq.early == e0) {
			traffic_round(&tr);
		}
		CHECK(ecmq_depth_now() == 32u);
	}

	/* 18. The host is in the middle of a frame on bulk OUT when a switch ends the transfer: the frame counts as dropped
	 * once, and the rest of it, which the host sends into the next transfer, does not reach en1. Both directions of
	 * the switch. */
	for (int c = 0; c < 2; c++) {
		reset_all();
		CHECK(sm8845_usbnet_set_depth(c == 0 ? 32u : 1u) == 0);
		struct traffic tr = { .total = 300, .host_reads = true, .rx_next = 8, .rx_seen = 8 };
		round_once();
		uint8_t b[ECM_FRAME_CAP];
		uint32_t off = 0;
		frame_fill(8, b);
		CHECK(!host_out_send(b, frame_len(8), &off, 1) && off == MPS); /* 1 of the 3 packets of a 1514 B frame */
		CHECK(sm8845_usbnet_set_depth(c == 0 ? 1u : 32u) == 0);
		round_once();
		CHECK(sim_out_cut == 1u && ecmq.out_cut == 1u && ecm_rx_drop == 1u);
		CHECK(host_out_send(b, frame_len(8), &off, 0)); /* the rest of the frame */
		tr.rx_next = tr.rx_seen = 9;
		uint32_t rounds = run_traffic(&tr, 5000);
		CHECK(traffic_done(&tr) && tr.bad == 0 && rounds < 1000u);
		CHECK(ecm_rx_drop == 1u && ecmq.out_cut == 1u && ecmq.bad_len == 0 && trb_errors == 0);
	}

	/* 19. A refused Start Transfer is retried in the next round; three in a row turn the queue off. */
	reset_all();
	CHECK(sm8845_usbnet_set_depth(32) == 0);
	sim_fail_start[P_ECM_OUT] = 1;
	{
		struct traffic tr = { .total = 300, .host_reads = true };
		uint32_t rounds = run_traffic(&tr, 5000);
		CHECK(traffic_done(&tr) && tr.bad == 0 && rounds < 100u);
		CHECK(ecmq.start_fail == 1u && ecmq.fallbacks == 0 && ecmq_depth_now() == 32u);
	}
	reset_all();
	CHECK(sm8845_usbnet_set_depth(32) == 0);
	sim_fail_start[P_ECM_OUT] = 3;
	{
		struct traffic tr = { .total = 300, .host_reads = true };
		uint32_t rounds = run_traffic(&tr, 5000);
		CHECK(traffic_done(&tr) && tr.bad == 0 && rounds < 1000u);
		CHECK(ecmq.start_fail == 3u && ecmq.fallbacks == 1u && ecmq_depth_now() == 1u);
		CHECK(strcmp(ecmq.why, "start transfer failed") == 0);
	}

	return failed;
}
