/*
 * Midi Fadester
 * Copyright (C) 2026 Jeffrey A. Brick
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#pragma once

#include <stdbool.h>
#include <util/threading.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * A gate for callbacks another component dispatches on its own threads (obs-websocket vendor requests). obs-websocket
 * copies a request's callback and lets go of its lock before it calls it, so unregistering the request does not stop
 * a call that is already on its way. Every callback enters the gate before it does anything and leaves it as the very
 * last thing it does. Closing the gate and the check in enter take the same mutex: a call either sees the gate closed
 * and turns back at once, or it is counted before the close, and mfd_call_gate_wait_idle waits for it to leave
 * (Codex review of 1.6.0, finding 1). A condition, not a timer. It lives in src/obs, not src/core, because it is
 * built on libobs's util/threading.h (R-TST-1 keeps src/core free of OBS); it holds no other OBS dependency, so
 * tests/test-call-gate.c runs it with libobs only.
 */
struct mfd_call_gate {
	pthread_mutex_t mutex;
	pthread_cond_t idle;
	int active;
	bool closed;
};

#define MFD_CALL_GATE_INIT                                                    \
	{                                                                     \
		PTHREAD_MUTEX_INITIALIZER, PTHREAD_COND_INITIALIZER, 0, false \
	}

/* For gates that are not statically initialised; a gate starts open. */
void mfd_call_gate_init(struct mfd_call_gate *gate);
void mfd_call_gate_free(struct mfd_call_gate *gate);

/* Opens the gate again (a module that registers again after a shutdown). */
void mfd_call_gate_open(struct mfd_call_gate *gate);

/* True: the call is counted and must call mfd_call_gate_leave. False: the gate is closed; return at once. */
bool mfd_call_gate_enter(struct mfd_call_gate *gate);
void mfd_call_gate_leave(struct mfd_call_gate *gate);

/* No call enters after this returns. */
void mfd_call_gate_close(struct mfd_call_gate *gate);

/* Waits until every counted call has left. Call after mfd_call_gate_close. */
void mfd_call_gate_wait_idle(struct mfd_call_gate *gate);

/* The number of counted calls (tests). */
int mfd_call_gate_active(struct mfd_call_gate *gate);

#ifdef __cplusplus
}
#endif
