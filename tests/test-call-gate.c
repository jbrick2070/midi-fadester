/*
 * Midi Fadester — test-call-gate
 * Copyright (C) 2026 Jeffrey A. Brick
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * The gate every obs-websocket vendor callback runs inside (Codex review of 1.6.0, finding 1). A fake dispatcher does
 * what obs-websocket does: it copies the registered callback under its lock, lets go of the lock and only then calls
 * it, so a call can still arrive after the request was unregistered. Shutdown closes the gate, unregisters, waits for
 * the gate to empty and then marks the module "unloaded". No callback body may run once that mark is set, and none may
 * still be inside when the wait returns.
 */

#include "obs/mfd-call-gate.h"
#include <util/threading.h>
#include <util/platform.h>
#include <stdio.h>
#include <string.h>

#define REQUIRE(cond)                                                                   \
	do {                                                                            \
		if (!(cond)) {                                                          \
			fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
			return 1;                                                       \
		}                                                                       \
	} while (0)

#define DISPATCHERS 6
#define ROUNDS 25

typedef void (*callback_fn)(void);

static struct mfd_call_gate g_gate = MFD_CALL_GATE_INIT;
static volatile long g_inside = 0;
static volatile bool g_unloaded = false;
static volatile long g_violations = 0;
static volatile long g_bodies = 0;
static volatile long g_turned_back = 0;
static volatile long g_dispatched = 0;

/* The registered callback, like the plugin's UTF-8 wrapper: enter first, leave last. */
static void gated_callback(void)
{
	if (!mfd_call_gate_enter(&g_gate)) {
		os_atomic_inc_long(&g_turned_back);
		return;
	}
	os_atomic_inc_long(&g_inside);
	if (os_atomic_load_bool(&g_unloaded)) {
		os_atomic_inc_long(&g_violations); /* would be running unloaded code */
	}
	os_atomic_inc_long(&g_bodies);
	for (volatile int i = 0; i < 200; ++i) {
	}
	if (os_atomic_load_bool(&g_unloaded)) {
		os_atomic_inc_long(&g_violations);
	}
	os_atomic_dec_long(&g_inside);
	mfd_call_gate_leave(&g_gate);
}

struct fake_dispatcher {
	pthread_mutex_t mutex;
	callback_fn registered;
	volatile bool stop;
};

static void *dispatcher_thread(void *arg)
{
	struct fake_dispatcher *d = arg;
	unsigned n = 0;
	while (!os_atomic_load_bool(&d->stop)) {
		pthread_mutex_lock(&d->mutex);
		callback_fn cb = d->registered;
		pthread_mutex_unlock(&d->mutex);
		/* obs-websocket's gap: the copy is taken, the lock is gone, the call has not started */
		if ((++n & 7U) == 0U) {
			os_sleep_ms(0);
		}
		if (cb) {
			cb();
		} else {
			/* a copy taken just before the unregister still calls; model it with the old pointer */
			gated_callback();
		}
		os_atomic_inc_long(&g_dispatched);
	}
	return NULL;
}

static int test_gate_basics(void)
{
	struct mfd_call_gate g;
	mfd_call_gate_init(&g);
	REQUIRE(mfd_call_gate_enter(&g));
	REQUIRE(mfd_call_gate_active(&g) == 1);
	mfd_call_gate_close(&g);
	REQUIRE(!mfd_call_gate_enter(&g)); /* closed: turned back, not counted */
	REQUIRE(mfd_call_gate_active(&g) == 1);
	mfd_call_gate_leave(&g);
	mfd_call_gate_wait_idle(&g); /* returns at once: nothing inside */
	REQUIRE(mfd_call_gate_active(&g) == 0);
	mfd_call_gate_open(&g);
	REQUIRE(mfd_call_gate_enter(&g));
	mfd_call_gate_leave(&g);
	mfd_call_gate_free(&g);
	return 0;
}

static int test_shutdown_under_load(void)
{
	for (int round = 0; round < ROUNDS; ++round) {
		struct fake_dispatcher d;
		memset(&d, 0, sizeof(d));
		REQUIRE(pthread_mutex_init(&d.mutex, NULL) == 0);
		os_atomic_store_bool(&g_unloaded, false);
		mfd_call_gate_open(&g_gate);
		d.registered = gated_callback;

		pthread_t th[DISPATCHERS];
		for (int i = 0; i < DISPATCHERS; ++i) {
			REQUIRE(pthread_create(&th[i], NULL, dispatcher_thread, &d) == 0);
		}
		const long start = os_atomic_load_long(&g_bodies);
		while (os_atomic_load_long(&g_bodies) - start < 2000L) {
			os_sleep_ms(0);
		}

		/* mfd_vendor_api_shutdown's order: close, unregister, wait, then the module may go */
		mfd_call_gate_close(&g_gate);
		pthread_mutex_lock(&d.mutex);
		d.registered = NULL;
		pthread_mutex_unlock(&d.mutex);
		mfd_call_gate_wait_idle(&g_gate);
		REQUIRE(os_atomic_load_long(&g_inside) == 0L);
		os_atomic_store_bool(&g_unloaded, true);

		/* late calls keep arriving through copied pointers; every one must turn back */
		const long back = os_atomic_load_long(&g_turned_back);
		const long late = os_atomic_load_long(&g_dispatched);
		while (os_atomic_load_long(&g_dispatched) - late < 500L) {
			os_sleep_ms(0);
		}
		REQUIRE(os_atomic_load_long(&g_turned_back) - back >= 500L - DISPATCHERS);
		os_atomic_store_bool(&d.stop, true);
		for (int i = 0; i < DISPATCHERS; ++i) {
			pthread_join(th[i], NULL);
		}
		pthread_mutex_destroy(&d.mutex);
		REQUIRE(os_atomic_load_long(&g_violations) == 0L);
		REQUIRE(os_atomic_load_long(&g_inside) == 0L);
	}
	return 0;
}

int main(void)
{
	REQUIRE(test_gate_basics() == 0);
	REQUIRE(test_shutdown_under_load() == 0);
	printf("test-call-gate: all passed\n");
	return 0;
}
