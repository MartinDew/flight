module;

#include "flight/defs.h"

export module flight:scheduler;

import std;
import :task;

export namespace flight {

// Worker pool fed by one lock-free MPMC queue (atomic_queue) of coroutine frame addresses.
class FLIGHT_API Scheduler {
public:
	struct Config {
		// 0 picks hardware_concurrency() - reserved_threads, clamped to at least one worker.
		std::uint32_t worker_count = 0;
		std::uint32_t reserved_threads = 3;
		// Rounded up to a power of two, minimum 64 (atomic_queue's index shuffling).
		std::uint32_t queue_capacity = 4096;
	};

	struct ScheduleAwaiter {
		Scheduler& scheduler;

		inline bool await_ready() const noexcept { return false; }
		// A full queue on a worker returns false, so the coroutine keeps running inline instead of blocking.
		inline bool await_suspend(std::coroutine_handle<> caller) { return scheduler.enqueue_job(caller); }
		inline void await_resume() const noexcept {}
	};

private:
	// atomic_queue's internal-linkage helpers can't be exposed from a module interface, so its state lives in the .cpp.
	struct State;
	std::unique_ptr<State> _state;

	struct Detached;
	static Detached _spawn_body(Scheduler& scheduler, Task<void> task);

public:
	Scheduler();
	explicit Scheduler(const Config& config);
	~Scheduler();
	Scheduler(const Scheduler&) = delete;
	Scheduler& operator=(const Scheduler&) = delete;

	// Queues job for a worker. Returns false only on a worker thread with a full queue: the caller must then
	// resume job itself. Other threads wait for space instead.
	bool enqueue_job(std::coroutine_handle<> job);

	// co_await schedule() moves the calling coroutine onto a worker thread.
	inline ScheduleAwaiter schedule() noexcept { return ScheduleAwaiter { *this }; }

	// Runs task on a worker and frees it when done. An exception escaping task calls std::terminate.
	void spawn(Task<void> task);

	std::uint32_t worker_count() const noexcept;

	// The scheduler that owns the calling worker thread, or nullptr off the pool.
	static Scheduler* current() noexcept;
};

} //namespace flight
