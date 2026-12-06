import std;
import flight;

namespace {

flight::Task<int> load_asset(int id) {
	co_return id * 10;
}

flight::Task<int> load_level(flight::Scheduler& scheduler) {
	auto [a, b, c] = co_await scheduler.when_all(load_asset(1), load_asset(2), load_asset(3));
	co_return a + b + c;
}

} //namespace

int main() {
	flight::Scheduler scheduler;
	std::println("workers: {}", scheduler.worker_count());
	std::println("level size: {}", flight::wait_for_task(scheduler.schedule(load_level(scheduler))));

	flight::JobGraph frame;
	auto physics = frame.add([] { std::println("physics"); });
	auto animation = frame.add([] { std::println("animation"); });
	auto render = frame.add([] { std::println("render"); });
	physics.precede(render);
	animation.precede(render);
	flight::wait_for_task(frame.run(scheduler));
	return 0;
}
