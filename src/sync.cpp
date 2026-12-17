module;

#include <coroutine>

#include "flight/assert.h"
#include "flight/defs.h"

module flight;

namespace flight {

Task<void> JobGraph::_run(Scheduler& scheduler, Priority priority) {
	FLIGHT_ASSERT(!_started, "a JobGraph runs only once");
	_started = true;
	_validate_acyclic();
	_scheduler = &scheduler;
	_priority = priority;
	co_await RunAwaiter { *this };
}

} //namespace flight
