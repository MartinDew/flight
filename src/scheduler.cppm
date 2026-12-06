module;

#include "flight/defs.h"

export module flight:scheduler;

import std;
import :task;
import :when_all;

export namespace flight {

// Worker pool fed by one lock-free MPMC queue (atomic_queue) of coroutine frame addresses.
class FLIGHT_API Scheduler {
public:
	struct Config {
		// 0 picks hardware_concurrency() - reserved_threads, clamped to at least one worker.
		std::uint32_t worker_count = 0;
		std::uint32_t reserved_threads = 1;
		// Rounded up to a power of two, minimum 64 (atomic_queue's index shuffling).
		std::uint32_t queue_capacity = 4096;
	};

private:
	struct ScheduleAwaiter {
		Scheduler& scheduler;

		inline bool await_ready() const noexcept { return false; }
		// A full queue on a worker returns false, so the coroutine keeps running inline instead of blocking.
		inline bool await_suspend(std::coroutine_handle<> caller) { return scheduler.enqueue_job(caller); }
		inline void await_resume() const noexcept {}
	};

	// atomic_queue's internal-linkage helpers can't be exposed from a module interface, so its state lives in the .cpp.
	struct State;
	std::unique_ptr<State> _state;

	struct Detached;
	static Detached _spawn_body(Scheduler& scheduler, Task<void> task);

	inline void _dispatch(std::coroutine_handle<> job) {
		if (!enqueue_job(job))
			job.resume();
	}

public:
	Scheduler();
	explicit Scheduler(const Config& config);
	~Scheduler();
	Scheduler(const Scheduler&) = delete;
	Scheduler& operator=(const Scheduler&) = delete;

	// Queues job for a worker. Returns false only on a worker thread with a full queue: the caller must then
	// resume job itself. Other threads wait for space instead.
	bool enqueue_job(std::coroutine_handle<> job);

	// Runs task on a worker. The awaiter gets its result (or exception) and continues on that worker.
	template <class T>
	Task<T> schedule(Task<T> task) {
		co_await ScheduleAwaiter { *this };
		co_return co_await std::move(task);
	}

	// Queues every task on a worker and completes when all have; same as when_all over schedule(task) for each.
	// Results keep task order; void becomes std::monostate. The awaiter resumes on the thread that finishes last.
	template <class... Ts>
	Task<std::tuple<detail::when_all_value_t<Ts>...>> when_all(Task<Ts>... tasks) {
		return detail::when_all_tuple([this](std::coroutine_handle<> job) { _dispatch(job); }, std::move(tasks)...);
	}

	template <class T>
	auto when_all(std::vector<Task<T>> tasks) {
		return detail::when_all_vector<T>([this](std::coroutine_handle<> job) { _dispatch(job); }, std::move(tasks));
	}

	// Runs task on a worker and frees it when done. An exception escaping task calls std::terminate.
	void spawn(Task<void> task);

	// Number of workers in the pool, not counting ones already asked to exit.
	std::uint32_t worker_count() const noexcept;
	std::uint32_t reserved_threads() const noexcept;

	// Hands one hardware thread back to the system: a worker exits after the job it is running, never mid-job.
	// Returns false (and changes nothing) if that would leave no worker. Doesn't block.
	bool reserve_thread();
	// Undoes one reserve_thread() by adding a worker (or cancelling a pending exit). False if nothing is reserved.
	bool drop_thread();

	// The scheduler that owns the calling worker thread, or nullptr off the pool.
	static Scheduler* current() noexcept;
};

} //namespace flight
