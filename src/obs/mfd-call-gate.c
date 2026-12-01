/*
 * Midi Fadester
 * Copyright (C) 2026 Jeffrey A. Brick
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "obs/mfd-call-gate.h"

void mfd_call_gate_init(struct mfd_call_gate *gate)
{
	pthread_mutex_init(&gate->mutex, NULL);
	pthread_cond_init(&gate->idle, NULL);
	gate->active = 0;
	gate->closed = false;
}

void mfd_call_gate_free(struct mfd_call_gate *gate)
{
	pthread_cond_destroy(&gate->idle);
	pthread_mutex_destroy(&gate->mutex);
}

void mfd_call_gate_open(struct mfd_call_gate *gate)
{
	pthread_mutex_lock(&gate->mutex);
	gate->closed = false;
	pthread_mutex_unlock(&gate->mutex);
}

bool mfd_call_gate_enter(struct mfd_call_gate *gate)
{
	pthread_mutex_lock(&gate->mutex);
	const bool entered = !gate->closed;
	if (entered) {
		gate->active++;
	}
	pthread_mutex_unlock(&gate->mutex);
	return entered;
}

void mfd_call_gate_leave(struct mfd_call_gate *gate)
{
	pthread_mutex_lock(&gate->mutex);
	if (--gate->active == 0) {
		pthread_cond_broadcast(&gate->idle);
	}
	pthread_mutex_unlock(&gate->mutex);
}

void mfd_call_gate_close(struct mfd_call_gate *gate)
{
	pthread_mutex_lock(&gate->mutex);
	gate->closed = true;
	pthread_mutex_unlock(&gate->mutex);
}

void mfd_call_gate_wait_idle(struct mfd_call_gate *gate)
{
	pthread_mutex_lock(&gate->mutex);
	while (gate->active > 0) {
		pthread_cond_wait(&gate->idle, &gate->mutex);
	}
	pthread_mutex_unlock(&gate->mutex);
}

int mfd_call_gate_active(struct mfd_call_gate *gate)
{
	pthread_mutex_lock(&gate->mutex);
	const int active = gate->active;
	pthread_mutex_unlock(&gate->mutex);
	return active;
}
