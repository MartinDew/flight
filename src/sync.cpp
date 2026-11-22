module;

#include "flight/defs.h"

module flight;

import std;

namespace flight {

namespace detail {

Task<void> when_all_void(std::vector<Task<void>> tasks) {
	WhenAllLatch latch { tasks.size() };
	std::vector<WhenAllChild<void>> children = make_when_all_children(tasks);
	co_await make_when_all_awaiter(latch, [&] {
		for (WhenAllChild<void>& child : children)
			child.start(latch);
	});
	for (WhenAllChild<void>& child : children)
		child.take();
}

} //namespace detail

Task<void> JobGraph::run(Scheduler& scheduler) {
	fassert(!_started, "a JobGraph runs only once");
	_started = true;
	_validate_acyclic();
	_scheduler = &scheduler;
	co_await RunAwaiter { *this };
}

} //namespace flight
