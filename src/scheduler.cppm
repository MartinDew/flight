module;

#include <concepts>
#include <coroutine>
#include <cstdint>
#include <exception>
#include <functional>
#include <memory>
#include <tuple>
#include <utility>
#include <variant>
#include <vector>

#include "flight/assert.h"
#include "flight/defs.h"

export module flight:scheduler;

import :task;
import :job;
import :when_all;

export namespace flight {

// Workers drain High before Normal before Low, so a steady stream of higher work can starve lower queues
// indefinitely; nothing ages or promotes waiting jobs.
enum class Priority : uint8_t {
	High,
	Normal,
	Low
};

// Worker pool fed by one lock-free MPMC queue (atomic_queue) of coroutine frame addresses per Priority.
class FLIGHT_API Scheduler {
public:
	struct Config {
		// 0 picks hardware_concurrency() - reserved_threads, clamped to at least one worker.
		uint32_t worker_count = 0;
		uint32_t reserved_threads = 1;
		// Per priority. Rounded up to a power of two, minimum 64 (atomic_queue's index shuffling).
		uint32_t queue_capacity = 4096;
	};

private:
	// atomic_queue's internal-linkage helpers can't be exposed from a module interface, so its state lives in the .cpp.
	struct State;
	std::unique_ptr<State> _state;

	inline void _dispatch(std::coroutine_handle<> job, Priority priority) {
		if (!enqueue_job(job, priority))
			job.resume();
	}

public:
	Scheduler();
	explicit Scheduler(const Config& config);
	~Scheduler();
	Scheduler(const Scheduler&) = delete;
	Scheduler& operator=(const Scheduler&) = delete;

	// Queues job for a worker. Returns false only on a worker thread with a full queue for that priority: the
	// caller must then resume job itself. Other threads wait for space instead.
	bool enqueue_job(std::coroutine_handle<> job, Priority priority = Priority::Normal);

	// Queues task on a worker now and returns its Job; a coroutine awaiting it continues on that worker. A full queue
	// on a worker runs the task inline first. The priority only orders the first start: a task that suspends and is
	// resumed later continues wherever its awaited work completes.
	template <class T>
	Job<T> schedule(Priority priority, Task<T> task) {
		return detail::start_job(std::move(task), [this, priority](std::coroutine_handle<> job) {
			_dispatch(job, priority);
		});
	}

	template <class T>
	Job<T> schedule(Task<T> task) {
		return schedule(Priority::Normal, std::move(task));
	}

	// schedule(task_from(f, args...)): runs a plain callable, or one returning a Task, on a worker. Arguments are
	// moved into the job; pass std::ref for references, which must then outlive it.
	template <class F, class... Args>
		requires std::invocable<F, Args...>
	auto schedule(Priority priority, F f, Args... args) {
		return schedule(priority, task_from(std::move(f), std::move(args)...));
	}

	template <class F, class... Args>
		requires std::invocable<F, Args...>
	auto schedule(F f, Args... args) {
		return schedule(Priority::Normal, std::move(f), std::move(args)...);
	}

	// Behaves like schedule(...).release() but skips the Job bookkeeping: starts the work and keeps no handle.
	// A result is discarded; an exception the work throws calls std::terminate.
	template <class T>
	void fire_and_forget(Priority priority, Task<T> task) {
		FLIGHT_ASSERT(task.valid(), "fire_and_forget: empty Task");
		_dispatch(detail::detached_body(std::move(task)).handle, priority);
	}

	template <class T>
	void fire_and_forget(Task<T> task) {
		fire_and_forget(Priority::Normal, std::move(task));
	}

	template <class F, class... Args>
		requires std::invocable<F, Args...>
	void fire_and_forget(Priority priority, F f, Args... args) {
		fire_and_forget(priority, task_from(std::move(f), std::move(args)...));
	}

	template <class F, class... Args>
		requires std::invocable<F, Args...>
	void fire_and_forget(F f, Args... args) {
		fire_and_forget(Priority::Normal, std::move(f), std::move(args)...);
	}

	// Queues every task on a worker now; the Job completes when all have. Results keep task order, void becomes
	// std::monostate. A coroutine awaiting it resumes on the thread that finishes last.
	template <class... Ts>
	Job<std::tuple<detail::when_all_value_t<Ts>...>> when_all(Priority priority, Task<Ts>... tasks) {
		auto all = detail::when_all_tuple(
				[this, priority](std::coroutine_handle<> job) { _dispatch(job, priority); }, std::move(tasks)...
		);
		return detail::start_job(std::move(all), detail::ResumeInline {});
	}

	template <class... Ts>
	Job<std::tuple<detail::when_all_value_t<Ts>...>> when_all(Task<Ts>... tasks) {
		return when_all(Priority::Normal, std::move(tasks)...);
	}

	template <class T>
	auto when_all(Priority priority, std::vector<Task<T>> tasks) {
		auto all = detail::when_all_vector(
				[this, priority](std::coroutine_handle<> job) { _dispatch(job, priority); }, std::move(tasks)
		);
		return detail::start_job(std::move(all), detail::ResumeInline {});
	}

	template <class T>
	auto when_all(std::vector<Task<T>> tasks) {
		return when_all(Priority::Normal, std::move(tasks));
	}

	// Number of workers in the pool, not counting ones already asked to exit.
	uint32_t worker_count() const noexcept;
	uint32_t reserved_threads() const noexcept;

	// Hands one hardware thread back to the system: a worker exits after the job it is running, never mid-job.
	// Returns false (and changes nothing) if that would leave no worker. Doesn't block.
	bool reserve_thread();
	// Undoes one reserve_thread() by adding a worker (or cancelling a pending exit). False if nothing is reserved.
	bool drop_thread();

	// The scheduler that owns the calling worker thread, or nullptr off the pool.
	static Scheduler* current() noexcept;
};

} //namespace flight
