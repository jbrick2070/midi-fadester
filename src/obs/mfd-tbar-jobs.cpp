/*
 * Midi Fadester
 * Copyright (C) 2026 Jeffrey A. Brick
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "obs/mfd-tbar-jobs.hpp"

#include <algorithm>
#include <cstring>
#include <utility>

namespace mfd {

void TbarDesk::open(Post post)
{
	std::lock_guard<std::mutex> lock(mutex_);
	post_ = std::move(post);
	closed_ = false;
	closed_flag_.store(false);
}

void TbarDesk::close()
{
	Post old;
	{
		std::lock_guard<std::mutex> lock(mutex_);
		closed_ = true;
		closed_flag_.store(true);
		old = std::move(post_);
		post_ = nullptr;
		cond_.notify_all();
	}
	/* `old` goes here, outside the lock */
}

bool TbarDesk::closed() const
{
	return closed_flag_.load();
}

uint64_t TbarDesk::epoch()
{
	std::lock_guard<std::mutex> lock(mutex_);
	return epoch_;
}

uint64_t TbarDesk::raise_epoch()
{
	std::lock_guard<std::mutex> lock(mutex_);
	if (running_.size() > 1) {
		return 0; /* a job inside another one's call: the outer one's epoch stays */
	}
	++epoch_;
	forget_floor_ = epoch_;
	return epoch_;
}

bool TbarDesk::current_job_fenced_out()
{
	std::lock_guard<std::mutex> lock(mutex_);
	if (running_.empty()) {
		return false;
	}
	const std::shared_ptr<Job> &job = running_.back();
	return job->fenced_by_epoch && job->door_epoch < forget_floor_;
}

void TbarDesk::run(const std::shared_ptr<Job> &job)
{
	{
		std::lock_guard<std::mutex> lock(mutex_);
		if (job->state != State::Waiting || closed_) {
			/* given up at the door (too late, or closed): it never runs */
			job->state = State::GivenUp;
			jobs_dropped_.fetch_add(1);
			cond_.notify_all();
			return;
		}
		if (!running_.empty()) {
			/* Another job is still in one of its calls into OBS, whose event loop runs this one (a listener's nested
			 * loop). Its work does not run (no record change, no list-reset raise): a fenced read answered here could
			 * not prove that the outer request is over, and a move or release could act under the outer one. A fenced
			 * read's door step has still raised epoch_. tbar_nested is a code Fadester's apps do not count as answered
			 * from OBS's thread (tbar_busy would prove their fence). */
			job->answer.status = MFD_TBAR_NESTED;
			job->state = State::Done;
			jobs_dropped_.fetch_add(1);
			cond_.notify_all();
			return;
		}
		if (job->fenced_by_epoch && job->door_epoch < forget_floor_) {
			/* posted before the list of used names started over: its throw name may no longer be in the list */
			job->answer.status = MFD_TBAR_STALE;
			job->state = State::Done;
			jobs_dropped_.fetch_add(1);
			cond_.notify_all();
			return;
		}
		job->state = State::Started;
		running_.push_back(job);
		cond_.notify_all();
	}
	/* taken off the running list however the work ends, by identity */
	struct RunningGuard {
		TbarDesk *desk;
		const Job *job;
		~RunningGuard()
		{
			std::lock_guard<std::mutex> lock(desk->mutex_);
			auto &list = desk->running_;
			list.erase(std::remove_if(list.begin(), list.end(),
						  [this](const std::shared_ptr<Job> &j) { return j.get() == job; }),
				   list.end());
		}
	};
	mfd_tbar_answer answer;
	std::memset(&answer, 0, sizeof(answer));
	{
		RunningGuard guard{this, job.get()};
		job->work(answer);
	}
	jobs_run_.fetch_add(1);
	std::lock_guard<std::mutex> lock(mutex_);
	job->answer = answer;
	job->state = State::Done;
	cond_.notify_all();
}

void TbarDesk::call(const mfd_tbar_request &req, Work work, mfd_tbar_answer &answer,
		    std::chrono::milliseconds start_wait, std::chrono::milliseconds done_wait)
{
	std::memset(&answer, 0, sizeof(answer));
	std::unique_lock<std::mutex> lock(mutex_);

	/* one step: closed, fence, stale, post */
	const mfd_tbar_door door = mfd_tbar_door_decide(closed_, &epoch_, &req);
	/* the answer carries the epoch of this step: a fenced read's own raise, never one that came after it */
	const uint64_t door_epoch = epoch_;
	answer.epoch = door_epoch;
	if (door == MFD_TBAR_DOOR_SHUTTING_DOWN) {
		answer.status = MFD_TBAR_SHUTTING_DOWN;
		return;
	}
	if (door == MFD_TBAR_DOOR_STALE) {
		answer.status = MFD_TBAR_STALE;
		return;
	}
	auto job = std::make_shared<Job>();
	job->work = std::move(work);
	job->fenced_by_epoch = req.kind != MFD_TBAR_READ;
	job->door_epoch = door_epoch;
	bool posted = false;
	if (post_) {
		posted = post_([this, job]() { run(job); });
	}
	if (!posted) {
		job->state = State::GivenUp;
		answer.status = MFD_TBAR_SHUTTING_DOWN;
		return;
	}

	const auto start_deadline = std::chrono::steady_clock::now() + start_wait;
	cond_.wait_until(lock, start_deadline, [&]() { return job->state != State::Waiting || closed_; });
	if (job->state == State::Waiting || job->state == State::GivenUp) {
		job->state = State::GivenUp; /* it will not run when OBS's thread gets to it */
		answer.epoch = door_epoch;
		answer.status = closed_ ? MFD_TBAR_SHUTTING_DOWN : MFD_TBAR_TIMEOUT;
		return;
	}

	const auto done_deadline = std::chrono::steady_clock::now() + done_wait;
	cond_.wait_until(lock, done_deadline, [&]() { return job->state == State::Done || closed_; });
	if (job->state == State::Done) {
		answer = job->answer;
		if (!answer.epoch_raised) {
			answer.epoch = door_epoch; /* a read that raised the epoch itself keeps the raised one */
		}
		return;
	}
	/* started and not done: still running, or closed meanwhile. It may have written. */
	answer.epoch = door_epoch;
	answer.status = MFD_TBAR_UNCONFIRMED;
}

} // namespace mfd
