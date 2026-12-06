module;

#include "flight/defs.h"

module flight;

import std;

namespace flight {

Task<void> JobGraph::_run(Scheduler& scheduler, Priority priority) {
	fassert(!_started, "a JobGraph runs only once");
	_started = true;
	_validate_acyclic();
	_scheduler = &scheduler;
	_priority = priority;
	co_await RunAwaiter { *this };
}

} //namespace flight
