/*
 * Midi Fadester
 * Copyright (C) 2026 Jeffrey A. Brick
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#pragma once

/*
 * The door of the T-bar requests (T-bar design v7, sections 3.1 and 3.2). obs-websocket calls a vendor request on its
 * own thread; the work must run on OBS's thread. The door takes one step under its mutex: closed -> shutting_down; a
 * fenced read raises the epoch; a move or release with another epoch -> tbar_stale; else the job is posted (queued),
 * and a post that fails -> shutting_down. Then the caller waits at most `start_wait` for the job to start (else the job
 * is given up and will never run: tbar_timeout) and at most `done_wait` more for it to end (else tbar_unconfirmed).
 * close() wakes every waiter; a waiter whose job has started does not wait for it then (tbar_unconfirmed).
 * A job that would start while another one is still running (an event loop spun inside the other one's call into OBS)
 * answers tbar_nested and its work does not run: no record change and no list-reset raise. A fenced read answered so
 * has still raised epoch_ in its door step (which only makes later requests stale).
 *
 * Standard C++ only: no Qt, no libobs. The post function is the caller's (obs/mfd-tbar.cpp posts to a plugin-owned
 * QObject; tests/test-tbar-jobs.cpp to a thread of its own). A job is held by shared_ptr: whoever lets go of it last
 * frees it, and freeing it makes no libobs call.
 */

#include "core/tbar-work.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <vector>

namespace mfd {

class TbarDesk {
public:
	using Work = std::function<void(mfd_tbar_answer &)>;
	using Post = std::function<bool(std::function<void()>)>;

	/* Opens the door with a post function (module load; again after a shutdown). The epoch keeps counting. */
	void open(Post post);
	/* Sets closed, forgets the post function and wakes every waiter. Never waits for a job. */
	void close();
	bool closed() const;
	uint64_t epoch();
	/* Raises the epoch (the record's list of used names started over) and returns the new value. Unlike a fenced
	 * read's raise, it also refuses moves and releases already posted under an older epoch: such a job answers
	 * tbar_stale when it starts and does not run its work, and one already running fails its next re-check
	 * (current_job_fenced_out). Returns 0 and raises nothing while more than one job is running (a job inside another
	 * one's call into OBS; a safety net, since such a job answers tbar_nested before its work runs): the outer one may
	 * not have its epoch taken from under it. Never called with the door's mutex held. */
	uint64_t raise_epoch();
	/* The innermost running job is a move or release posted under an epoch older than the last raise_epoch(). False
	 * when no job is running. OBS's thread. */
	bool current_job_fenced_out();

	/* The door step, the post and the waits. *answer gets the job's answer, or the door's own, and the epoch as it was
	 * in the door step (for a fenced read, the value it raised it to). */
	void call(const mfd_tbar_request &req, Work work, mfd_tbar_answer &answer, std::chrono::milliseconds start_wait,
		  std::chrono::milliseconds done_wait);

#ifdef MFD_ENGINE_TEST_HOOKS
	/* Jobs that ran their work, and jobs that were given up before they could (tests). */
	int jobs_run() const { return jobs_run_.load(); }
	int jobs_dropped() const { return jobs_dropped_.load(); }
#endif

private:
	enum class State { Waiting, Started, Done, GivenUp };
	struct Job {
		State state = State::Waiting;
		Work work;
		mfd_tbar_answer answer{};
		bool fenced_by_epoch = false; /* a move or release: checked against forget_floor_ when it starts */
		uint64_t door_epoch = 0;
	};
	/* the job whose work is under way. A job whose turn comes while it is not empty answers tbar_nested and is never
	 * added, so it holds at most one; the code that handles more is a safety net. */
	std::vector<std::shared_ptr<Job>> running_;

	void run(const std::shared_ptr<Job> &job);

	std::mutex mutex_;
	std::condition_variable cond_;
	bool closed_ = true;
	std::atomic<bool> closed_flag_{true};
	uint64_t epoch_ = 1;
	/* the epoch raise_epoch() last raised to: a move or release posted under an older one never runs (a fenced
	 * read's raise does not set it: a move posted before the fence still runs, in post order) */
	uint64_t forget_floor_ = 0;
	Post post_;
	std::atomic<int> jobs_run_{0};
	std::atomic<int> jobs_dropped_{0};
};

} // namespace mfd
