/*
 * Midi Fadester
 * Copyright (C) 2026 Jeffrey A. Brick
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#pragma once

/*
 * The references a T-bar job (or OBS's "transition stopped" event) holds on output 0's sources while it compares their
 * identities (T-bar design v7, 3.4). Scopes nest: a job may run OBS code that sends the event, whose handler takes
 * references of its own. Each scope takes a mark when it begins and releases only what was pushed since its mark, so
 * an inner scope never frees what an outer one still uses. The slice is taken out of the stack before anything is
 * released, so a release that runs code which pushes or releases again (a source destroyed on its last reference)
 * never sees it twice. Standard C++ only; tests/test-tbar-jobs.cpp runs it with a release of its own.
 */

#include <cstddef>
#include <vector>

namespace mfd {

class RefStack {
public:
	using Release = void (*)(void *);

	explicit RefStack(Release release) : release_(release) {}

	size_t mark() const { return refs_.size(); }
	size_t size() const { return refs_.size(); }
	void push(void *ref) { refs_.push_back(ref); }

	/* Releases everything pushed since mark, the last first. */
	void release_since(size_t mark)
	{
		if (mark >= refs_.size()) {
			return;
		}
		std::vector<void *> drop(refs_.begin() + static_cast<std::ptrdiff_t>(mark), refs_.end());
		refs_.resize(mark);
		for (auto it = drop.rbegin(); it != drop.rend(); ++it) {
			release_(*it);
		}
	}

private:
	Release release_;
	std::vector<void *> refs_;
};

} // namespace mfd
