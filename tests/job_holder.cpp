module;

#include <coroutine>

module flight_tests.job_holder;

import flight;

namespace flight_tests {

namespace {

flight::Task<Payload> make_payload(int value) {
	co_return Payload { value };
}

} //namespace

void JobHolder::start(flight::Scheduler& scheduler, int value) {
	job = scheduler.schedule(make_payload(value));
}

} //namespace flight_tests
