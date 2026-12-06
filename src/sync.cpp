module;

#include "flight/defs.h"

module flight;

import std;

namespace flight {

Task<void> JobGraph::_run(Scheduler& scheduler) {
	fassert(!_started, "a JobGraph runs only once");
	_started = true;
	_validate_acyclic();
	_scheduler = &scheduler;
	co_await RunAwaiter { *this };
}

} //namespace flight
