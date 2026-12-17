// Throughput benchmarks: the raw atomic_queue variants the scheduler could use, then the scheduler itself.
#include <atomic_queue/atomic_queue.h>
#include <cstdint>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <coroutine>
#include <cstddef>
#include <iostream>
#include <mutex>
#include <print>
#include <thread>
#include <vector>

import flight;

namespace {

using Clock = std::chrono::steady_clock;

constexpr unsigned QUEUE_CAPACITY = 4096;

// Locking baseline. atomic_queue_mutex.h isn't used: it needs pthread spinlocks, missing on Windows and macOS.
class MutexQueue {
	std::mutex _mutex;
	std::vector<uintptr_t> _ring = std::vector<uintptr_t>(QUEUE_CAPACITY);
	std::size_t _head = 0;
	std::size_t _size = 0;

public:
	bool try_push(uintptr_t value) {
		std::scoped_lock lock { _mutex };
		if (_size == _ring.size())
			return false;
		_ring[(_head + _size++) % _ring.size()] = value;
		return true;
	}

	bool try_pop(uintptr_t& value) {
		std::scoped_lock lock { _mutex };
		if (_size == 0)
			return false;
		value = _ring[_head];
		_head = (_head + 1) % _ring.size();
		--_size;
		return true;
	}
};

// N producers and N consumers move `per_producer` values each through the queue.
template <class Queue>
double queue_mops(Queue& queue, unsigned threads, unsigned per_producer) {
	std::atomic<bool> go { false };
	std::atomic<uint64_t> checksum { 0 };
	std::vector<std::jthread> pool;
	for (unsigned t = 0; t < threads; ++t) {
		pool.emplace_back([&] {
			while (!go.load(std::memory_order_acquire)) {
			}
			for (uintptr_t i = 1; i <= per_producer; ++i)
				while (!queue.try_push(i)) {
				}
		});
		pool.emplace_back([&] {
			while (!go.load(std::memory_order_acquire)) {
			}
			uint64_t sum = 0;
			uintptr_t item = 0;
			for (unsigned i = 0; i < per_producer; ++i) {
				while (!queue.try_pop(item)) {
				}
				sum += item;
			}
			checksum.fetch_add(sum);
		});
	}
	const auto start = Clock::now();
	go.store(true, std::memory_order_release);
	pool.clear();
	const double seconds = std::chrono::duration<double>(Clock::now() - start).count();
	const uint64_t expected = uint64_t { threads } * per_producer * (per_producer + 1) / 2;
	if (checksum.load() != expected)
		std::println(std::cerr, "checksum mismatch");
	return threads * double(per_producer) / seconds / 1e6;
}

flight::Task<void> empty_job(std::atomic<int>& done) {
	done.fetch_add(1, std::memory_order_relaxed);
	co_return;
}

flight::Task<int> tree(flight::Scheduler& scheduler, int depth) {
	if (depth == 0)
		co_return 1;
	auto [left, right] = co_await scheduler.when_all(tree(scheduler, depth - 1), tree(scheduler, depth - 1));
	co_return left + right;
}

} //namespace

int main() {
	const unsigned max_pairs = std::max(1u, std::thread::hardware_concurrency() / 2);
	constexpr unsigned per_producer = 1'000'000;

	std::println("queue throughput, Mops/s    {:>8} {:>8} {:>8}", "B", "B2", "Mutex");
	for (unsigned pairs = 1; pairs <= max_pairs; pairs *= 2) {
		atomic_queue::AtomicQueueB<uintptr_t> b { QUEUE_CAPACITY };
		atomic_queue::AtomicQueueB2<uintptr_t> b2 { QUEUE_CAPACITY };
		MutexQueue mutex;
		std::println(
				"  {:2} producer/consumer pairs {:8.1f} {:8.1f} {:8.1f}",
				pairs,
				queue_mops(b, pairs, per_producer),
				queue_mops(b2, pairs, per_producer),
				queue_mops(mutex, pairs, per_producer)
		);
	}

	flight::Scheduler scheduler;
	std::println("scheduler, {} workers:", scheduler.worker_count());
	{
		constexpr int jobs = 1'000'000;
		std::atomic<int> done { 0 };
		const auto start = Clock::now();
		for (int i = 0; i < jobs; ++i)
			scheduler.fire_and_forget(empty_job(done));
		while (done.load(std::memory_order_relaxed) != jobs) {
		}
		const double seconds = std::chrono::duration<double>(Clock::now() - start).count();
		std::println("  1M fire-and-forget jobs  {:8.1f} Mjobs/s", jobs / seconds / 1e6);
	}
	{
		constexpr int depth = 18;
		const auto start = Clock::now();
		const int leaves = scheduler.schedule(tree(scheduler, depth)).wait();
		const double seconds = std::chrono::duration<double>(Clock::now() - start).count();
		const double tasks = 2.0 * leaves - 1;
		std::println("  when_all tree depth {}   {:8.1f} Mtasks/s", depth, tasks / seconds / 1e6);
	}
	return 0;
}
