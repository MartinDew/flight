#include <coroutine>
#include <exception>
#include <print>

import flight;

namespace {

flight::Task<int> load_asset(int id) {
	co_return id * 10;
}

flight::Task<int> load_level(flight::Scheduler& scheduler) {
	// Starts the three loads on workers at once; results keep argument order.
	auto [a, b, c] = co_await scheduler.when_all(load_asset(1), load_asset(2), load_asset(3));
	co_return a + b + c;
}

} //namespace

int main() {
	flight::Scheduler scheduler;

	// Start now and block until done.
	std::println("level size: {}", scheduler.schedule(load_level(scheduler)).wait());

	// Start now, collect later: plain callables work too, and the loop keeps going while the job runs.
	flight::Job<int> checksum = scheduler.schedule([](int seed) { return seed * 31 + 7; }, 42);
	int polls = 0;
	while (!checksum.done())
		++polls;
	std::println("checksum {} after {} polls", checksum.result(), polls);

	// Fire and forget: no handle is kept; an exception the work throws calls std::terminate.
	scheduler.fire_and_forget([] { std::println("background work"); });

	// A dependency graph: render runs after physics and animation.
	flight::JobGraph frame;
	auto physics = frame.add([] { std::println("physics"); });
	auto animation = frame.add([] { std::println("animation"); });
	auto render = frame.add([] { std::println("render"); });
	physics.precede(render);
	animation.precede(render);
	frame.run(scheduler).wait();
	return 0;
}
