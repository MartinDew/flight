// An importer whose interface completes Job<T> while another unit instantiates start_job for it.
export module flight_tests.job_holder;

import std;
import flight;

export namespace flight_tests {

struct Payload {
	int value = 0;
};

struct JobHolder {
	flight::Job<Payload> job;

	void start(flight::Scheduler& scheduler, int value);
};

} //namespace flight_tests
