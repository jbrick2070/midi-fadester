/*
 * Midi Fadester — test-tbar-jobs
 * Copyright (C) 2026 Jeffrey A. Brick
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * The door of the T-bar requests (T-bar design v7, 3.1 and 3.2; checklist M6-M10). A thread of the test's own stands
 * in for OBS's thread: it runs posted jobs in order, and can hold them back or drop them. The door's step is one step
 * under its mutex (closed, fence, stale, post); a job not started in time is given up and never runs; a started job
 * that does not end in time is unconfirmed; close() wakes every waiter and never waits for a started job; a job is
 * freed by whoever lets go of it last; and a move racing a fenced read is refused or posted first.
 */

#include "obs/mfd-tbar-jobs.hpp"
#include "obs/mfd-tbar-refs.hpp"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

#define REQUIRE(cond)                                                                        \
	do {                                                                                 \
		if (!(cond)) {                                                               \
			std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
			return 1;                                                            \
		}                                                                            \
	} while (0)

using namespace std::chrono;
using ms = std::chrono::milliseconds;

/* OBS's thread, for the test */
class FakeUiThread {
public:
	FakeUiThread() : thread_([this]() { loop(); }) {}
	~FakeUiThread()
	{
		{
			std::lock_guard<std::mutex> lock(m_);
			stop_ = true;
			cv_.notify_all();
		}
		thread_.join();
	}
	bool post(std::function<void()> fn)
	{
		std::lock_guard<std::mutex> lock(m_);
		if (refuse_) {
			return false;
		}
		q_.push_back(std::move(fn));
		cv_.notify_all();
		return true;
	}
	void hold(bool h)
	{
		std::lock_guard<std::mutex> lock(m_);
		hold_ = h;
		cv_.notify_all();
	}
	void refuse(bool r)
	{
		std::lock_guard<std::mutex> lock(m_);
		refuse_ = r;
	}
	/* Qt drops the events of a receiver that is deleted: the functors go without running */
	void drop_all()
	{
		std::deque<std::function<void()>> gone;
		std::lock_guard<std::mutex> lock(m_);
		gone.swap(q_);
	}
	/* An event loop run from inside a job (a listener's): the next queued job runs here, nested. OBS's thread only. */
	bool run_one_now()
	{
		std::function<void()> fn;
		{
			std::lock_guard<std::mutex> lock(m_);
			if (q_.empty()) {
				return false;
			}
			fn = std::move(q_.front());
			q_.pop_front();
		}
		fn();
		return true;
	}
	size_t queued()
	{
		std::lock_guard<std::mutex> lock(m_);
		return q_.size();
	}
	void drain()
	{
		for (;;) {
			{
				std::lock_guard<std::mutex> lock(m_);
				if (q_.empty() && !busy_) {
					return;
				}
			}
			std::this_thread::yield();
		}
	}

private:
	void loop()
	{
		std::unique_lock<std::mutex> lock(m_);
		for (;;) {
			cv_.wait(lock, [this]() { return stop_ || (!hold_ && !q_.empty()); });
			if (stop_) {
				return;
			}
			auto fn = std::move(q_.front());
			q_.pop_front();
			busy_ = true;
			lock.unlock();
			fn();
			fn = nullptr;
			lock.lock();
			busy_ = false;
		}
	}
	std::mutex m_;
	std::condition_variable cv_;
	std::deque<std::function<void()>> q_;
	bool hold_ = false, stop_ = false, refuse_ = false, busy_ = false;
	std::thread thread_;
};

static mfd::TbarDesk::Post poster(FakeUiThread &ui)
{
	return [&ui](std::function<void()> fn) {
		return ui.post(std::move(fn));
	};
}

static mfd_tbar_request read_req(bool fence)
{
	mfd_tbar_request r;
	std::memset(&r, 0, sizeof(r));
	r.kind = MFD_TBAR_READ;
	r.fence = fence;
	return r;
}

static mfd_tbar_request move_req(uint64_t epoch)
{
	mfd_tbar_request r;
	std::memset(&r, 0, sizeof(r));
	r.kind = MFD_TBAR_MOVE;
	r.epoch = epoch;
	r.from = 0;
	r.to = 10;
	std::snprintf(r.throw_name, sizeof(r.throw_name), "t");
	return r;
}

static const ms kStart(150);
static const ms kDone(300);

static mfd::TbarDesk::Work ok_work(std::atomic<int> *ran = nullptr)
{
	return [ran](mfd_tbar_answer &a) {
		a.status = MFD_TBAR_OK;
		a.has_tick = true;
		a.tick = 7;
		if (ran) {
			ran->fetch_add(1);
		}
	};
}

/* A job runs on OBS's thread and its answer comes back with the epoch */
static int test_plain_call()
{
	FakeUiThread ui;
	mfd::TbarDesk desk;
	desk.open(poster(ui));
	std::atomic<int> ran{0};
	mfd_tbar_answer a;
	desk.call(read_req(false), ok_work(&ran), a, kStart, kDone);
	REQUIRE(a.status == MFD_TBAR_OK && a.tick == 7 && a.epoch == 1 && ran.load() == 1);
	desk.call(read_req(true), ok_work(&ran), a, kStart, kDone);
	REQUIRE(a.status == MFD_TBAR_OK && a.epoch == 2);
	desk.call(move_req(2), ok_work(&ran), a, kStart, kDone);
	REQUIRE(a.status == MFD_TBAR_OK && a.epoch == 2 && ran.load() == 3);
	desk.close();
	return 0;
}

/* M6: closed, stale and a failed post are answered at the door, and nothing is posted */
static int test_door_step()
{
	FakeUiThread ui;
	mfd::TbarDesk desk;
	std::atomic<int> ran{0};
	mfd_tbar_answer a;
	desk.call(read_req(false), ok_work(&ran), a, kStart, kDone); /* never opened */
	REQUIRE(a.status == MFD_TBAR_SHUTTING_DOWN && ui.queued() == 0);
	desk.open(poster(ui));
	desk.call(move_req(5), ok_work(&ran), a, kStart, kDone);
	REQUIRE(a.status == MFD_TBAR_STALE && a.epoch == 1 && ui.queued() == 0 && ran.load() == 0);
	ui.refuse(true); /* the receiver is gone */
	desk.call(move_req(1), ok_work(&ran), a, kStart, kDone);
	REQUIRE(a.status == MFD_TBAR_SHUTTING_DOWN && ran.load() == 0);
	ui.refuse(false);
	desk.close();
	desk.call(read_req(true), ok_work(&ran), a, kStart, kDone);
	REQUIRE(a.status == MFD_TBAR_SHUTTING_DOWN && desk.epoch() == 1); /* closed: the fence is not raised */
	REQUIRE(ran.load() == 0);
	return 0;
}

/* M7: not started in time -> tbar_timeout, and the job never runs; started and not done in time -> unconfirmed */
static int test_time_limits()
{
	FakeUiThread ui;
	mfd::TbarDesk desk;
	desk.open(poster(ui));
	std::atomic<int> ran{0};
	mfd_tbar_answer a;
	ui.hold(true);
	const auto t0 = steady_clock::now();
	desk.call(move_req(1), ok_work(&ran), a, kStart, kDone);
	const auto waited = duration_cast<ms>(steady_clock::now() - t0).count();
	REQUIRE(a.status == MFD_TBAR_TIMEOUT && waited >= 140 && waited < 1000);
	ui.hold(false);
	ui.drain();
	REQUIRE(ran.load() == 0 && desk.jobs_dropped() == 1 && desk.jobs_run() == 0);

	std::atomic<bool> release{false};
	const auto t1 = steady_clock::now();
	desk.call(
		move_req(1),
		[&](mfd_tbar_answer &ans) {
			while (!release.load()) {
				std::this_thread::yield();
			}
			ans.status = MFD_TBAR_OK;
		},
		a, kStart, kDone);
	const auto waited2 = duration_cast<ms>(steady_clock::now() - t1).count();
	REQUIRE(a.status == MFD_TBAR_UNCONFIRMED && waited2 >= 290 && waited2 < 1500);
	release.store(true);
	ui.drain();
	REQUIRE(desk.jobs_run() == 1);
	desk.close();
	return 0;
}

/* M8: close wakes every waiter; a waiter whose job started does not wait for it */
static int test_close_wakes()
{
	FakeUiThread ui;
	mfd::TbarDesk desk;
	desk.open(poster(ui));
	mfd_tbar_answer a;
	std::atomic<int> ran{0};

	/* waiting for the start */
	ui.hold(true);
	std::thread closer([&]() {
		std::this_thread::sleep_for(ms(30));
		desk.close();
	});
	auto t0 = steady_clock::now();
	desk.call(move_req(1), ok_work(&ran), a, ms(5000), ms(5000));
	auto waited = duration_cast<ms>(steady_clock::now() - t0).count();
	closer.join();
	REQUIRE(a.status == MFD_TBAR_SHUTTING_DOWN && waited < 1000);
	ui.hold(false);
	ui.drain();
	REQUIRE(ran.load() == 0); /* posted before the close, never run after it */

	/* waiting for a started job that does not end */
	desk.open(poster(ui));
	std::atomic<bool> started{false}, release{false};
	std::thread closer2([&]() {
		while (!started.load()) {
			std::this_thread::yield();
		}
		desk.close();
	});
	t0 = steady_clock::now();
	desk.call(
		move_req(1),
		[&](mfd_tbar_answer &ans) {
			started.store(true);
			while (!release.load()) {
				std::this_thread::yield();
			}
			ans.status = MFD_TBAR_OK;
		},
		a, ms(5000), ms(5000));
	waited = duration_cast<ms>(steady_clock::now() - t0).count();
	closer2.join();
	REQUIRE(a.status == MFD_TBAR_UNCONFIRMED && waited < 1000);
	release.store(true);
	ui.drain();
	return 0;
}

/* M9: opened again after a close it works, the epoch keeps counting; a job the receiver drops is freed */
static int test_reopen_and_free()
{
	FakeUiThread ui;
	mfd::TbarDesk desk;
	mfd_tbar_answer a;
	desk.open(poster(ui));
	desk.call(read_req(true), ok_work(), a, kStart, kDone);
	REQUIRE(a.status == MFD_TBAR_OK && a.epoch == 2);
	desk.close();
	desk.open(poster(ui));
	desk.call(read_req(true), ok_work(), a, kStart, kDone);
	REQUIRE(a.status == MFD_TBAR_OK && a.epoch == 3);

	auto sentinel = std::make_shared<int>(1);
	ui.hold(true);
	desk.call(
		move_req(3), [sentinel](mfd_tbar_answer &ans) { ans.status = MFD_TBAR_OK; }, a, ms(20), kDone);
	REQUIRE(a.status == MFD_TBAR_TIMEOUT && sentinel.use_count() == 2); /* the queued job holds it */
	desk.close();
	ui.drop_all(); /* the receiver deleted */
	REQUIRE(sentinel.use_count() == 1);
	ui.hold(false);
	return 0;
}

/* M10: a move racing a fenced read is refused (stale) or was posted first. All jobs run in post order; the k-th fenced
 * read in that order makes the epoch 1 + k, so every move that ran must carry exactly the epoch of the fences before
 * it. */
static int test_fence_races()
{
	FakeUiThread ui;
	mfd::TbarDesk desk;
	desk.open(poster(ui));
	std::mutex log_m;
	std::vector<std::pair<bool, uint64_t>> ran; /* (fence, epoch the move named) in run order */
	std::atomic<int> stale{0}, moved{0};
	const int rounds = 400;

	std::thread mover([&]() {
		for (int i = 0; i < rounds; ++i) {
			mfd_tbar_request r = move_req(desk.epoch());
			if (i % 2) {
				r.kind = MFD_TBAR_RELEASE; /* M10 names both */
				r.from = 5;
				r.end = MFD_TBAR_END_TAKE;
			}
			mfd_tbar_answer a;
			desk.call(
				r,
				[&, r](mfd_tbar_answer &ans) {
					std::lock_guard<std::mutex> lock(log_m);
					ran.emplace_back(false, r.epoch);
					ans.status = MFD_TBAR_OK;
				},
				a, ms(5000), ms(5000));
			if (a.status == MFD_TBAR_STALE) {
				stale.fetch_add(1);
			} else if (a.status == MFD_TBAR_OK) {
				moved.fetch_add(1);
			}
		}
	});
	std::thread fencer([&]() {
		for (int i = 0; i < rounds; ++i) {
			mfd_tbar_answer a;
			desk.call(
				read_req(true),
				[&](mfd_tbar_answer &ans) {
					std::lock_guard<std::mutex> lock(log_m);
					ran.emplace_back(true, 0);
					ans.status = MFD_TBAR_OK;
				},
				a, ms(5000), ms(5000));
		}
	});
	mover.join();
	fencer.join();
	ui.drain();
	uint64_t epoch = 1;
	int moves = 0;
	for (const auto &e : ran) {
		if (e.first) {
			++epoch;
		} else {
			REQUIRE(e.second == epoch);
			++moves;
		}
	}
	REQUIRE(epoch == 1 + (uint64_t)rounds && moves == moved.load() && moves + stale.load() == rounds);
	desk.close();
	return 0;
}

/* M6, looped: callers on many threads, the door closed and opened again under them; every call comes back */
static int test_close_races()
{
	FakeUiThread ui;
	mfd::TbarDesk desk;
	desk.open(poster(ui));
	std::atomic<bool> stop{false};
	std::atomic<int> answered{0}, odd{0};
	std::vector<std::thread> callers;
	for (int t = 0; t < 4; ++t) {
		callers.emplace_back([&, t]() {
			while (!stop.load()) {
				mfd_tbar_answer a;
				const mfd_tbar_request r = (t % 2) ? read_req(true) : move_req(desk.epoch());
				desk.call(r, ok_work(), a, ms(50), ms(50));
				switch (a.status) {
				case MFD_TBAR_OK:
				case MFD_TBAR_STALE:
				case MFD_TBAR_SHUTTING_DOWN:
				case MFD_TBAR_TIMEOUT:
				case MFD_TBAR_UNCONFIRMED:
					break;
				default:
					odd.fetch_add(1);
				}
				answered.fetch_add(1);
			}
		});
	}
	for (int i = 0; i < 60; ++i) {
		std::this_thread::sleep_for(ms(2));
		desk.close();
		std::this_thread::sleep_for(ms(1));
		desk.open(poster(ui));
	}
	stop.store(true);
	for (auto &c : callers) {
		c.join();
	}
	desk.close();
	ui.drain();
	REQUIRE(odd.load() == 0 && answered.load() > 0);
	return 0;
}

/* The record's list of used names started over: the job raises the epoch from OBS's thread while its caller waits (no
 * deadlock), its answer keeps the door's epoch, and every move under the old epoch is stale from then on */
static int test_raise_epoch_from_a_job()
{
	FakeUiThread ui;
	mfd::TbarDesk desk;
	desk.open(poster(ui));
	mfd_tbar_answer a;
	desk.call(
		move_req(1),
		[&desk](mfd_tbar_answer &ans) {
			desk.raise_epoch();
			ans.status = MFD_TBAR_STALE;
		},
		a, kStart, kDone);
	REQUIRE(a.status == MFD_TBAR_STALE && a.epoch == 1 && desk.epoch() == 2);
	std::atomic<int> ran{0};
	desk.call(move_req(1), ok_work(&ran), a, kStart, kDone);
	REQUIRE(a.status == MFD_TBAR_STALE && ran.load() == 0);
	desk.call(read_req(false), ok_work(&ran), a, kStart, kDone);
	REQUIRE(a.status == MFD_TBAR_OK && a.epoch == 2);
	desk.call(move_req(2), ok_work(&ran), a, kStart, kDone);
	REQUIRE(a.status == MFD_TBAR_OK && ran.load() == 2);
	desk.close();
	return 0;
}

/* At most 5 s for the test's own callers to reach the queue: a hang fails the test instead of the run */
static bool wait_queued(FakeUiThread &ui, size_t n)
{
	const auto deadline = steady_clock::now() + seconds(5);
	while (ui.queued() < n) {
		if (steady_clock::now() > deadline) {
			return false;
		}
		std::this_thread::yield();
	}
	return true;
}

/* Sonnet QA of 6f9f391, MUST: two moves queued under epoch E; the first starts the list of used names over (raises the
 * epoch): the second, already past the door, answers tbar_stale when it starts and never runs its work. A fenced read
 * does not do this (test_fence_races): only the list starting over refuses jobs already posted. */
static int test_raise_epoch_refuses_queued_moves()
{
	FakeUiThread ui;
	mfd::TbarDesk desk;
	desk.open(poster(ui));
	ui.hold(true);
	std::atomic<int> ran{0};
	mfd_tbar_answer first, second, release;
	mfd_tbar_request rel = move_req(1);
	rel.kind = MFD_TBAR_RELEASE;
	const std::function<void()> callers[] = {
		[&]() {
			desk.call(
				move_req(1),
				[&desk](mfd_tbar_answer &ans) {
					desk.raise_epoch();
					ans.status = MFD_TBAR_STALE;
				},
				first, ms(5000), ms(5000));
		},
		[&]() { desk.call(move_req(1), ok_work(&ran), second, ms(5000), ms(5000)); },
		[&]() { desk.call(rel, ok_work(&ran), release, ms(5000), ms(5000)); },
	};
	std::vector<std::thread> workers;
	bool queued_in_time = true;
	for (const auto &caller : callers) {
		workers.emplace_back(caller);
		if (!wait_queued(ui, workers.size())) {
			queued_in_time = false; /* let them go and wait for them before failing */
			break;
		}
	}
	ui.hold(false);
	for (auto &w : workers) {
		w.join();
	}
	REQUIRE(queued_in_time);
	REQUIRE(first.status == MFD_TBAR_STALE && first.epoch == 1);
	REQUIRE(second.status == MFD_TBAR_STALE && second.epoch == 1 && ran.load() == 0);
	REQUIRE(release.status == MFD_TBAR_STALE && release.epoch == 1 && ran.load() == 0);
	REQUIRE(desk.epoch() == 2);
	/* a read gives the new epoch, and a move under it runs */
	desk.call(read_req(false), ok_work(&ran), first, kStart, kDone);
	REQUIRE(first.status == MFD_TBAR_OK && first.epoch == 2 && ran.load() == 1);
	desk.call(move_req(2), ok_work(&ran), first, kStart, kDone);
	REQUIRE(first.status == MFD_TBAR_OK && ran.load() == 2);
	desk.close();
	return 0;
}

/*
 * Round 3 (Codex MUST and SHOULD): a job that would start while another one is still running (an event loop spun inside
 * the outer job's call into OBS) does not run its work and answers tbar_nested, never tbar_busy (which Fadester's apps
 * count as answered from OBS's thread): a fenced read there is not "ok" (it could not prove that the outer request is
 * over), and a move under a fresh name takes nothing over. The outer job goes on and completes. `inner` is the request
 * queued behind the outer job; `inner_work_ran` says whether its work ran.
 */
static int nested_job_case(const mfd_tbar_request &inner_req, mfd_tbar_answer &outer, mfd_tbar_answer &inner,
			   bool &inner_work_ran, bool &nested_loop_ran)
{
	FakeUiThread ui;
	mfd::TbarDesk desk;
	desk.open(poster(ui));
	ui.hold(true);
	inner_work_ran = false;
	nested_loop_ran = false;
	bool outer_done = false;
	std::vector<std::thread> workers;
	workers.emplace_back([&]() {
		desk.call(
			move_req(1),
			[&](mfd_tbar_answer &ans) {
				nested_loop_ran = ui.run_one_now(); /* the inner job's turn comes here */
				outer_done = true;
				ans.status = MFD_TBAR_OK;
				ans.has_tick = true;
				ans.tick = 10;
			},
			outer, ms(5000), ms(5000));
	});
	bool queued_in_time = wait_queued(ui, 1);
	if (queued_in_time) {
		workers.emplace_back([&]() {
			desk.call(
				inner_req,
				[&](mfd_tbar_answer &ans) {
					inner_work_ran = true;
					ans.status = MFD_TBAR_OK;
				},
				inner, ms(5000), ms(5000));
		});
		queued_in_time = wait_queued(ui, 2);
	}
	ui.hold(false);
	for (auto &w : workers) {
		w.join();
	}
	REQUIRE(queued_in_time && outer_done);
	REQUIRE(!desk.current_job_fenced_out()); /* nothing running any more */
	desk.close();
	return 0;
}

static int test_nested_jobs_answer_nested()
{
	mfd_tbar_answer outer, inner;
	bool ran = true, looped = false;
	/* a fenced read inside the outer move's call: tbar_nested, not ok; its door step had raised the epoch (2) */
	REQUIRE(nested_job_case(read_req(true), outer, inner, ran, looped) == 0);
	REQUIRE(looped && !ran && inner.status == MFD_TBAR_NESTED && inner.epoch == 2 && !inner.has_state);
	REQUIRE(outer.status == MFD_TBAR_OK && outer.tick == 10 && outer.epoch == 1);
	/* a plain read too */
	REQUIRE(nested_job_case(read_req(false), outer, inner, ran, looped) == 0);
	REQUIRE(looped && !ran && inner.status == MFD_TBAR_NESTED && outer.status == MFD_TBAR_OK);
	/* a move under a fresh name (a takeover from above 0): tbar_nested, its work never runs, so no record opens or ends */
	mfd_tbar_request takeover = move_req(1);
	takeover.from = 400;
	takeover.to = 500;
	std::snprintf(takeover.throw_name, sizeof(takeover.throw_name), "fresh-name-B");
	REQUIRE(nested_job_case(takeover, outer, inner, ran, looped) == 0);
	REQUIRE(looped && !ran && inner.status == MFD_TBAR_NESTED && outer.status == MFD_TBAR_OK);

	/* defence in depth: the door never raises the epoch for the list starting over with two jobs running; run alone,
	 * a move that raises it is fenced out from then on, a read is not */
	FakeUiThread ui;
	mfd::TbarDesk desk;
	desk.open(poster(ui));
	bool fenced_after = false, read_fenced = true;
	mfd_tbar_answer a;
	desk.call(
		move_req(1),
		[&](mfd_tbar_answer &ans) {
			const bool before = desk.current_job_fenced_out();
			fenced_after = !before && desk.raise_epoch() == 2 && desk.current_job_fenced_out();
			ans.status = MFD_TBAR_STALE;
		},
		a, kStart, kDone);
	REQUIRE(fenced_after && a.status == MFD_TBAR_STALE);
	desk.call(
		read_req(false),
		[&](mfd_tbar_answer &ans) {
			read_fenced = desk.raise_epoch() != 3 || desk.current_job_fenced_out();
			ans.status = MFD_TBAR_OK;
		},
		a, kStart, kDone);
	REQUIRE(!read_fenced);
	desk.close();
	return 0;
}

/* Sonnet QA of 6f9f391, SHOULD: a read whose work started the list over answers with the raised epoch (its answer says
 * so with epoch_raised), so the app's next move under it is not stale; an ordinary read keeps its door's epoch */
static int test_read_that_raised_answers_the_new_epoch()
{
	FakeUiThread ui;
	mfd::TbarDesk desk;
	desk.open(poster(ui));
	mfd_tbar_answer a;
	desk.call(
		read_req(false),
		[&desk](mfd_tbar_answer &ans) {
			ans.epoch = desk.raise_epoch();
			ans.epoch_raised = true;
			ans.status = MFD_TBAR_OK;
		},
		a, kStart, kDone);
	REQUIRE(a.status == MFD_TBAR_OK && a.epoch == 2 && desk.epoch() == 2);
	std::atomic<int> ran{0};
	desk.call(move_req(a.epoch), ok_work(&ran), a, kStart, kDone);
	REQUIRE(a.status == MFD_TBAR_OK && a.epoch == 2 && ran.load() == 1);
	/* a work that sets an epoch without saying it raised one does not change the answer's */
	desk.call(
		read_req(false),
		[](mfd_tbar_answer &ans) {
			ans.epoch = 99;
			ans.status = MFD_TBAR_OK;
		},
		a, kStart, kDone);
	REQUIRE(a.status == MFD_TBAR_OK && a.epoch == 2);
	desk.close();
	return 0;
}

/* Sonnet [MUST]: a job's answer carries the epoch of its own door step, not one a later fence raised while it waited */
static int test_answer_epoch_is_the_door_epoch()
{
	FakeUiThread ui;
	mfd::TbarDesk desk;
	desk.open(poster(ui));
	ui.hold(true);
	mfd_tbar_answer first, second;
	std::thread a([&]() { desk.call(read_req(true), ok_work(), first, ms(5000), ms(5000)); });
	while (ui.queued() < 1) {
		std::this_thread::yield();
	}
	std::thread b([&]() { desk.call(read_req(true), ok_work(), second, ms(5000), ms(5000)); });
	while (ui.queued() < 2) {
		std::this_thread::yield();
	}
	ui.hold(false);
	a.join();
	b.join();
	REQUIRE(first.status == MFD_TBAR_OK && first.epoch == 2);
	REQUIRE(second.status == MFD_TBAR_OK && second.epoch == 3);
	/* a move posted under epoch 3, answered after a later fence: it says 3 */
	ui.hold(true);
	mfd_tbar_answer moved, fenced;
	std::thread c([&]() { desk.call(move_req(3), ok_work(), moved, ms(5000), ms(5000)); });
	while (ui.queued() < 1) {
		std::this_thread::yield();
	}
	std::thread d([&]() { desk.call(read_req(true), ok_work(), fenced, ms(5000), ms(5000)); });
	while (ui.queued() < 2) {
		std::this_thread::yield();
	}
	ui.hold(false);
	c.join();
	d.join();
	REQUIRE(moved.status == MFD_TBAR_OK && moved.epoch == 3 && fenced.epoch == 4);

	/* agy r1 #2: a read (4), a move (4), then a fenced read (5), all queued: the first read answers 4 */
	ui.hold(true);
	mfd_tbar_answer r1, m1, f1;
	std::thread e([&]() { desk.call(read_req(false), ok_work(), r1, ms(5000), ms(5000)); });
	while (ui.queued() < 1) {
		std::this_thread::yield();
	}
	std::thread f([&]() { desk.call(move_req(4), ok_work(), m1, ms(5000), ms(5000)); });
	while (ui.queued() < 2) {
		std::this_thread::yield();
	}
	std::thread h([&]() { desk.call(read_req(true), ok_work(), f1, ms(5000), ms(5000)); });
	while (ui.queued() < 3) {
		std::this_thread::yield();
	}
	ui.hold(false);
	e.join();
	f.join();
	h.join();
	REQUIRE(r1.epoch == 4 && m1.status == MFD_TBAR_OK && m1.epoch == 4 && f1.epoch == 5);
	desk.close();
	return 0;
}

/* Codex r2 #3, agy r2: references are scoped. An event handled inside a job releases only its own; a release that
 * re-enters (pushes and releases a scope of its own) never touches the slice being released twice */
static std::vector<int> g_released;
static mfd::RefStack *g_stack = nullptr;
static int g_reenter_on = -1;
static int g_token[8];

static void note_release(void *p)
{
	const int id = static_cast<int>(static_cast<int *>(p) - g_token);
	g_released.push_back(id);
	if (id == g_reenter_on) { /* a source destroyed on its last reference runs code that scopes refs of its own */
		g_reenter_on = -1;
		const size_t inner = g_stack->mark();
		g_stack->push(&g_token[7]);
		g_stack->release_since(inner);
	}
}

static int test_ref_scopes()
{
	mfd::RefStack refs(note_release);
	g_stack = &refs;
	const size_t job = refs.mark();
	refs.push(&g_token[0]);
	refs.push(&g_token[1]);
	{ /* OBS's "transition stopped" event, handled inside the job */
		const size_t event = refs.mark();
		refs.push(&g_token[2]);
		refs.release_since(event);
	}
	REQUIRE(g_released.size() == 1 && g_released[0] == 2 && refs.size() == 2); /* the job's are still held */
	refs.push(&g_token[3]);
	g_reenter_on = 1;
	refs.release_since(job);
	/* 3, 1 (whose release re-entered and released 7 alone), 0; nothing twice */
	REQUIRE(g_released.size() == 5 && g_released[1] == 3 && g_released[2] == 1 && g_released[3] == 7 &&
		g_released[4] == 0);
	REQUIRE(refs.size() == 0);
	refs.release_since(0); /* nothing left: nothing happens */
	REQUIRE(g_released.size() == 5);
	g_stack = nullptr;
	return 0;
}

int main()
{
	REQUIRE(test_plain_call() == 0);
	REQUIRE(test_door_step() == 0);
	REQUIRE(test_time_limits() == 0);
	REQUIRE(test_close_wakes() == 0);
	REQUIRE(test_reopen_and_free() == 0);
	REQUIRE(test_fence_races() == 0);
	REQUIRE(test_close_races() == 0);
	REQUIRE(test_answer_epoch_is_the_door_epoch() == 0);
	REQUIRE(test_raise_epoch_from_a_job() == 0);
	REQUIRE(test_raise_epoch_refuses_queued_moves() == 0);
	REQUIRE(test_read_that_raised_answers_the_new_epoch() == 0);
	REQUIRE(test_nested_jobs_answer_nested() == 0);
	REQUIRE(test_ref_scopes() == 0);
	std::printf("test-tbar-jobs: PASS\n");
	return 0;
}
