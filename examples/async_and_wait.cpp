#include <atomic>
#include <chrono>
#include <coroutine>
#include <cstddef>
#include <iostream>
#include <thread>

import flight;

static std::atomic_bool flag { false };

flight::Task<void> async_test() {
	size_t test { 0 };
	while (!flag.load(std::memory_order_acquire)) {
		std::cout << "Number of iterations while waiting on main thread: " << test++ << std::endl;
	}
	co_return;
}

int main() {
	std::this_thread::sleep_for(std::chrono::milliseconds(100));

	flight::Scheduler scheduler;
	std::cout << "starting task\n";
	auto task = scheduler.schedule(async_test());
	std::this_thread::sleep_for(std::chrono::seconds(5));
	std::cout << "setting flag to true\n";
	flag.store(true, std::memory_order_release);
	task.wait();
}