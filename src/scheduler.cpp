module;

#include <atomic_queue/atomic_queue.h>

module flight;

import std;

namespace flight {

namespace {

thread_local Scheduler* current_scheduler = nullptr;

// Attempts made before a thread stops spinning and sleeps on an atomic.
constexpr int SPIN_COUNT = 64;

std::uint32_t resolve_worker_count(const Scheduler::Config& config) {
	if (config.worker_count > 0)
		return config.worker_count;
	const std::int64_t hardware = std::thread::hardware_concurrency();
	return static_cast<std::uint32_t>(std::max<std::int64_t>(1, hardware - config.reserved_threads));
}

} //namespace

struct Scheduler::State {
	// Frames travel as integers: coroutine_handle can't be NIL (not structural), and MSVC rejects a pointer NIL.
	atomic_queue::AtomicQueueB<std::uintptr_t> queue;
	alignas(atomic_queue::CACHE_LINE_SIZE) std::atomic<std::uint32_t> epoch { 0 };
	std::atomic<std::uint32_t> sleepers { 0 };
	std::atomic<bool> stopping { false };
	alignas(atomic_queue::CACHE_LINE_SIZE) std::atomic<std::uint32_t> space { 0 };
	std::atomic<std::uint32_t> full_waiters { 0 };
	std::atomic<std::int64_t> live_detached { 0 };
	std::vector<std::jthread> workers;

	explicit State(std::uint32_t capacity) : queue(capacity) {}

	void stop() noexcept {
		stopping.store(true, std::memory_order_seq_cst);
		epoch.fetch_add(1, std::memory_order_seq_cst);
		epoch.notify_all();
	}

	void run(Scheduler* owner) {
		current_scheduler = owner;
		for (;;) {
			std::uintptr_t job = 0;
			if (pop(job)) {
				std::coroutine_handle<>::from_address(reinterpret_cast<void*>(job)).resume();
				continue;
			}
			if (stopping.load(std::memory_order_acquire))
				break;
			sleep();
		}
		current_scheduler = nullptr;
	}

	bool pop(std::uintptr_t& job) noexcept {
		for (int i = 0; i < SPIN_COUNT; ++i) {
			if (queue.try_pop(job)) {
				on_popped();
				return true;
			}
			atomic_queue::spin_loop_pause();
		}
		return false;
	}

	void sleep() noexcept {
		sleepers.fetch_add(1, std::memory_order_seq_cst);
		// Pairs with the fence in wake_one: the producer sees this sleeper, or this thread sees its push.
		std::atomic_thread_fence(std::memory_order_seq_cst);
		const std::uint32_t seen = epoch.load(std::memory_order_seq_cst);
		if (queue.was_empty() && !stopping.load(std::memory_order_seq_cst))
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

	void push_blocking(std::uintptr_t job) noexcept {
		for (int i = 0; i < SPIN_COUNT; ++i) {
			atomic_queue::spin_loop_pause();
			if (queue.try_push(job))
				return;
		}
		full_waiters.fetch_add(1, std::memory_order_seq_cst);
		// Pairs with the fence in on_popped: a popper sees this waiter, or this thread sees the freed slot.
		std::atomic_thread_fence(std::memory_order_seq_cst);
		for (;;) {
			const std::uint32_t seen = space.load(std::memory_order_seq_cst);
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

// Starts suspended so the ramp returns before any worker can run (and free) the frame.
struct Scheduler::Detached {
	struct promise_type {
		Detached get_return_object() noexcept {
			return Detached { std::coroutine_handle<promise_type>::from_promise(*this) };
		}
		std::suspend_always initial_suspend() const noexcept { return {}; }
		std::suspend_never final_suspend() const noexcept { return {}; }
		void return_void() const noexcept {}
		void unhandled_exception() const noexcept { std::terminate(); }
	};

	std::coroutine_handle<promise_type> handle;
};

Scheduler::Detached Scheduler::_spawn_body(Scheduler& scheduler, Task<void> task) {
	co_await std::move(task);
#ifndef NDEBUG
	scheduler._state->live_detached.fetch_sub(1, std::memory_order_relaxed);
#endif
}

Scheduler::Scheduler() : Scheduler(Config {}) {
}

Scheduler::Scheduler(const Config& config) : _state(std::make_unique<State>(config.queue_capacity)) {
	const std::uint32_t count = resolve_worker_count(config);
	_state->workers.reserve(count);
	try {
		for (std::uint32_t i = 0; i < count; ++i)
			_state->workers.emplace_back([this] { _state->run(this); });
	} catch (...) {
		_state->stop();
		throw;
	}
}

Scheduler::~Scheduler() {
	fassert(current_scheduler != this, "a Scheduler can't be destroyed from one of its own workers");
	_state->stop();
	// Workers drain the queue before exiting, so this join also finishes queued work.
	_state->workers.clear();
#ifndef NDEBUG
	fassert(_state->live_detached.load() == 0, "Scheduler destroyed while spawned tasks were still suspended");
#endif
}

Scheduler* Scheduler::current() noexcept {
	return current_scheduler;
}

std::uint32_t Scheduler::worker_count() const noexcept {
	return static_cast<std::uint32_t>(_state->workers.size());
}

bool Scheduler::enqueue_job(std::coroutine_handle<> job) {
	fassert(static_cast<bool>(job), "enqueue_job: null coroutine handle");
	const auto address = reinterpret_cast<std::uintptr_t>(job.address());
	if (!_state->queue.try_push(address)) {
		if (current_scheduler == this)
			return false;
		_state->push_blocking(address);
	}
	_state->wake_one();
	return true;
}

void Scheduler::spawn(Task<void> task) {
	fassert(task.valid(), "spawn: empty Task");
#ifndef NDEBUG
	_state->live_detached.fetch_add(1, std::memory_order_relaxed);
#endif
	std::coroutine_handle<> body = _spawn_body(*this, std::move(task)).handle;
	if (!enqueue_job(body))
		body.resume();
}

} //namespace flight
