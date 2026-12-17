module;

#include <atomic_queue/atomic_queue.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <coroutine>
#include <cstddef>
#include <cstdint>
#include <list>
#include <memory>
#include <mutex>
#include <thread>

#include "flight/assert.h"

module flight;

namespace flight {

namespace {

thread_local Scheduler* current_scheduler = nullptr;

// Attempts made before a thread stops spinning and sleeps on an atomic.
constexpr int SPIN_COUNT = 64;
constexpr std::size_t PRIORITY_COUNT = 3;

uint32_t resolve_worker_count(const Scheduler::Config& config) {
	if (config.worker_count > 0)
		return config.worker_count;
	const int64_t hardware = std::thread::hardware_concurrency();
	return static_cast<uint32_t>(std::max<int64_t>(1, hardware - config.reserved_threads));
}

} //namespace

struct Scheduler::State {
	// Frames travel as integers: coroutine_handle can't be NIL (not structural), and MSVC rejects a pointer NIL.
	using Queue = atomic_queue::AtomicQueueB<uintptr_t>;
	// Indexed by Priority; workers scan from High to Low.
	std::array<Queue, PRIORITY_COUNT> queues;
	alignas(atomic_queue::CACHE_LINE_SIZE) std::atomic<uint32_t> epoch { 0 };
	std::atomic<uint32_t> sleepers { 0 };
	std::atomic<bool> stopping { false };
	alignas(atomic_queue::CACHE_LINE_SIZE) std::atomic<uint32_t> space { 0 };
	std::atomic<uint32_t> full_waiters { 0 };

	struct Worker {
		std::jthread thread;
		std::atomic<bool> exited { false };
	};

	// Guards workers, reserved and the spawn/cancel decisions; list nodes keep Worker addresses stable.
	std::mutex pool_mutex;
	std::list<Worker> workers;
	uint32_t reserved = 0;
	// Workers asked to exit; each one claims a slot only between jobs, so a running job always finishes.
	std::atomic<uint32_t> pending_retire { 0 };
	// Workers that are or will stay in the pool (live minus pending retirements).
	std::atomic<uint32_t> target { 0 };

	explicit State(uint32_t capacity) : queues { Queue(capacity), Queue(capacity), Queue(capacity) } {}

	bool all_empty() const noexcept {
		for (const auto& queue : queues)
			if (!queue.was_empty())
				return false;
		return true;
	}

	// Needs pool_mutex.
	void spawn_worker(Scheduler* owner) {
		Worker& worker = workers.emplace_back();
		try {
			worker.thread = std::jthread([this, owner, &worker] { run(owner, worker); });
		} catch (...) {
			workers.pop_back();
			throw;
		}
		target.fetch_add(1, std::memory_order_relaxed);
	}

	// Needs pool_mutex. Joins workers that have already left their loop.
	void reap() {
		std::erase_if(workers, [](Worker& worker) { return worker.exited.load(std::memory_order_acquire); });
	}

	bool try_retire() noexcept {
		uint32_t pending = pending_retire.load(std::memory_order_seq_cst);
		while (pending > 0) {
			if (pending_retire.compare_exchange_weak(pending, pending - 1, std::memory_order_seq_cst))
				return true;
		}
		return false;
	}

	void stop() noexcept {
		stopping.store(true, std::memory_order_seq_cst);
		epoch.fetch_add(1, std::memory_order_seq_cst);
		epoch.notify_all();
	}

	void run(Scheduler* owner, Worker& self) {
		current_scheduler = owner;
		for (;;) {
			if (try_retire())
				break;
			uintptr_t job = 0;
			if (pop(job)) {
				std::coroutine_handle<>::from_address(reinterpret_cast<void*>(job)).resume();
				continue;
			}
			if (stopping.load(std::memory_order_acquire))
				break;
			sleep();
		}
		current_scheduler = nullptr;
		self.exited.store(true, std::memory_order_release);
	}

	bool pop(uintptr_t& job) noexcept {
		for (int i = 0; i < SPIN_COUNT; ++i) {
			for (auto& queue : queues) {
				if (queue.try_pop(job)) {
					on_popped();
					return true;
				}
			}
			atomic_queue::spin_loop_pause();
		}
		return false;
	}

	void sleep() noexcept {
		sleepers.fetch_add(1, std::memory_order_seq_cst);
		// Pairs with the fence in wake_one: the producer sees this sleeper, or this thread sees its push.
		std::atomic_thread_fence(std::memory_order_seq_cst);
		const uint32_t seen = epoch.load(std::memory_order_seq_cst);
		if (all_empty() && !stopping.load(std::memory_order_seq_cst) &&
			pending_retire.load(std::memory_order_seq_cst) == 0)
			epoch.wait(seen, std::memory_order_seq_cst);
		sleepers.fetch_sub(1, std::memory_order_relaxed);
	}

	void wake_one() noexcept {
		std::atomic_thread_fence(std::memory_order_seq_cst);
		if (sleepers.load(std::memory_order_relaxed) > 0) {
			epoch.fetch_add(1, std::memory_order_seq_cst);
			epoch.notify_one();
		}
	}

	void push_blocking(Queue& queue, uintptr_t job) noexcept {
		for (int i = 0; i < SPIN_COUNT; ++i) {
			atomic_queue::spin_loop_pause();
			if (queue.try_push(job))
				return;
		}
		full_waiters.fetch_add(1, std::memory_order_seq_cst);
		// Pairs with the fence in on_popped: a popper sees this waiter, or this thread sees the freed slot.
		std::atomic_thread_fence(std::memory_order_seq_cst);
		for (;;) {
			const uint32_t seen = space.load(std::memory_order_seq_cst);
			if (queue.try_push(job))
				break;
			space.wait(seen, std::memory_order_seq_cst);
		}
		full_waiters.fetch_sub(1, std::memory_order_relaxed);
	}

	void on_popped() noexcept {
		std::atomic_thread_fence(std::memory_order_seq_cst);
		if (full_waiters.load(std::memory_order_relaxed) > 0) {
			space.fetch_add(1, std::memory_order_seq_cst);
			space.notify_all();
		}
	}
};

Scheduler::Scheduler() : Scheduler(Config {}) {
}

Scheduler::Scheduler(const Config& config) : _state(std::make_unique<State>(config.queue_capacity)) {
	const uint32_t count = resolve_worker_count(config);
	_state->reserved = config.reserved_threads;
	try {
		for (uint32_t i = 0; i < count; ++i)
			_state->spawn_worker(this);
	} catch (...) {
		_state->stop();
		throw;
	}
}

Scheduler::~Scheduler() {
	FLIGHT_ASSERT(current_scheduler != this, "a Scheduler can't be destroyed from one of its own workers");
	_state->stop();
	// Workers drain the queue before exiting, so this join also finishes queued work.
	{
		std::scoped_lock lock { _state->pool_mutex };
		_state->workers.clear();
	}
}

Scheduler* Scheduler::current() noexcept {
	return current_scheduler;
}

bool detail::on_worker_thread() noexcept {
	return current_scheduler != nullptr;
}

uint32_t Scheduler::worker_count() const noexcept {
	return _state->target.load(std::memory_order_relaxed);
}

uint32_t Scheduler::reserved_threads() const noexcept {
	std::scoped_lock lock { _state->pool_mutex };
	return _state->reserved;
}

bool Scheduler::reserve_thread() {
	std::scoped_lock lock { _state->pool_mutex };
	if (_state->target.load(std::memory_order_relaxed) <= 1)
		return false;
	++_state->reserved;
	_state->target.fetch_sub(1, std::memory_order_relaxed);
	_state->pending_retire.fetch_add(1, std::memory_order_seq_cst);
	// Same fence/epoch handshake as stop(): a sleeper either sees the retirement or wakes for it.
	_state->epoch.fetch_add(1, std::memory_order_seq_cst);
	_state->epoch.notify_all();
	_state->reap();
	return true;
}

bool Scheduler::drop_thread() {
	std::scoped_lock lock { _state->pool_mutex };
	if (_state->reserved == 0)
		return false;
	// Cancelling a retirement nobody has claimed yet keeps that worker instead of starting another.
	if (_state->try_retire())
		_state->target.fetch_add(1, std::memory_order_relaxed);
	else
		_state->spawn_worker(this);
	--_state->reserved;
	_state->reap();
	return true;
}

bool Scheduler::enqueue_job(std::coroutine_handle<> job, Priority priority) {
	FLIGHT_ASSERT(static_cast<bool>(job), "enqueue_job: null coroutine handle");
	FLIGHT_ASSERT(static_cast<std::size_t>(priority) < PRIORITY_COUNT, "enqueue_job: invalid Priority");
	auto& queue = _state->queues[static_cast<std::size_t>(priority)];
	const auto address = reinterpret_cast<uintptr_t>(job.address());
	if (!queue.try_push(address)) {
		if (current_scheduler == this)
			return false;
		_state->push_blocking(queue, address);
	}
	_state->wake_one();
	return true;
}

} //namespace flight
