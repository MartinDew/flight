module;

#include <atomic>
#include <coroutine>
#include <cstdint>
#include <exception>
#include <iostream>
#include <print>
#include <type_traits>
#include <utility>

#include "flight/assert.h"
#include "flight/defs.h"

export module flight:job;

import :task;

export namespace flight {

template <class T>
class Job;

namespace detail {

// True on any Scheduler's worker thread. Defined with the scheduler, which this partition can't import.
FLIGHT_API bool on_worker_thread() noexcept;

// Job state word: running, done, or the address of the one coroutine awaiting the job (frames are aligned, so > 1).
inline constexpr uintptr_t JOB_RUNNING = 0;
inline constexpr uintptr_t JOB_DONE = 1;

template <class T>
struct JobPromise;

template <class T>
struct JobFrame {
	using promise_type = JobPromise<T>;
	std::coroutine_handle<JobPromise<T>> handle;
};

// The frame is shared by the running body and the Job handle; whichever lets go last destroys it.
template <class T>
struct JobPromise : PromiseResult<T> {
	std::atomic<uintptr_t> state { JOB_RUNNING };
	std::atomic<uint8_t> refs { 2 };
	// Written only by the handle's owner, before it releases its reference.
	bool observed = false;

	static void release(std::coroutine_handle<JobPromise> self) noexcept {
		JobPromise& promise = self.promise();
		if (promise.refs.fetch_sub(1, std::memory_order_acq_rel) != 1)
			return;
		if (!promise.observed && promise.result.has_exception()) {
			std::println(std::cerr, "flight: a Job's exception was never read (handle dropped or result() not called)");
			std::terminate();
		}
		self.destroy();
	}

	struct FinalAwaiter {
		bool await_ready() const noexcept { return false; }
		// Reads only locals after release: the handle's owner may destroy the frame as soon as refs drops.
		std::coroutine_handle<> await_suspend(std::coroutine_handle<JobPromise> self) const noexcept {
			std::atomic<uintptr_t>& state = self.promise().state;
			const uintptr_t awaiting = state.exchange(JOB_DONE, std::memory_order_acq_rel);
			state.notify_all();
			release(self);
			if (awaiting != JOB_RUNNING)
				return std::coroutine_handle<>::from_address(reinterpret_cast<void*>(awaiting));
			return std::noop_coroutine();
		}
		void await_resume() const noexcept {}
	};

	JobFrame<T> get_return_object() noexcept { return { std::coroutine_handle<JobPromise>::from_promise(*this) }; }
	std::suspend_always initial_suspend() const noexcept { return {}; }
	FinalAwaiter final_suspend() const noexcept { return {}; }
};

template <class T>
JobFrame<T> job_body(Task<T> task) {
	if constexpr (std::is_void_v<T>)
		co_await std::move(task);
	else
		co_return co_await std::move(task);
}

// Frame for work nobody will collect: no refcount or state word, it frees itself at the end like a dropped Job.
struct DetachedFrame {
	struct promise_type {
		inline DetachedFrame get_return_object() noexcept {
			return { std::coroutine_handle<promise_type>::from_promise(*this) };
		}
		inline std::suspend_always initial_suspend() const noexcept { return {}; }
		inline std::suspend_never final_suspend() const noexcept { return {}; }
		inline void return_void() const noexcept {}
		[[noreturn]] inline void unhandled_exception() const noexcept {
			std::println(std::cerr, "flight: an exception from fire_and_forget work was never read");
			std::terminate();
		}
	};

	std::coroutine_handle<promise_type> handle;
};

template <class T>
DetachedFrame detached_body(Task<T> task) {
	co_await std::move(task);
}

} //namespace detail

} //namespace flight

namespace flight::detail {

// Builds a Job from its frame. A friend class, not a friend function template: GCC drops the latter's friendship
// when an importer's module interface completes Job<T> and another unit instantiates start_job.
struct JobAccess {
	template <class T>
	static Job<T> make(std::coroutine_handle<JobPromise<T>> handle) noexcept;
};

} //namespace flight::detail

export namespace flight {

// A running task: co_await it in a coroutine; in plain code, poll done()/result() or block with wait().
// Dropping it doesn't stop the task; an exception nobody reads calls std::terminate.
template <class T>
class [[nodiscard]] Job {
public:
	using Handle = std::coroutine_handle<detail::JobPromise<T>>;

private:
	Handle _handle;

	explicit Job(Handle handle) noexcept : _handle(handle) {}

	void _release() noexcept {
		if (_handle)
			detail::JobPromise<T>::release(std::exchange(_handle, {}));
	}

	friend struct detail::JobAccess;

public:
	Job() noexcept = default;
	Job(Job&& other) noexcept : _handle(std::exchange(other._handle, {})) {}
	Job& operator=(Job&& other) noexcept {
		if (this != &other) {
			_release();
			_handle = std::exchange(other._handle, {});
		}
		return *this;
	}
	Job(const Job&) = delete;
	Job& operator=(const Job&) = delete;
	~Job() { _release(); }

	bool valid() const noexcept { return static_cast<bool>(_handle); }

	// Gives up the handle: the job keeps running and frees itself when done. Unlike Task::release() nothing is
	// returned, so an exception the job throws can no longer be read and calls std::terminate.
	void release() noexcept { _release(); }

	bool done() const noexcept {
		return _handle && _handle.promise().state.load(std::memory_order_acquire) == detail::JOB_DONE;
	}

	// The task's value, or rethrows its exception. Only once, and only after done().
	T result() {
		FLIGHT_ASSERT(done(), "Job::result() before the job is done; check done() or co_await it");
		detail::JobPromise<T>& promise = _handle.promise();
		FLIGHT_ASSERT(!promise.observed, "Job::result() read twice");
		promise.observed = true;
		return promise.result.take();
	}

	// Blocks the calling thread until the job is done, then returns result(). The plain-code counterpart of
	// co_await: never call it on a worker thread, where it would hold the worker hostage.
	T wait() {
		FLIGHT_ASSERT(!detail::on_worker_thread(), "Job::wait() would block a worker thread; co_await the job instead");
		FLIGHT_ASSERT(valid(), "wait() on an empty Job");
		std::atomic<uintptr_t>& state = _handle.promise().state;
		for (uintptr_t seen = state.load(std::memory_order_acquire); seen != detail::JOB_DONE;
			 seen = state.load(std::memory_order_acquire))
		{
			FLIGHT_ASSERT(seen == detail::JOB_RUNNING, "Job::wait() on a Job a coroutine is already awaiting");
			state.wait(seen, std::memory_order_acquire);
		}
		return result();
	}

	auto operator co_await() && noexcept {
		struct Awaiter {
			Job& job;

			bool await_ready() const noexcept { return job.done(); }
			// Fails only when the job finished meanwhile; the caller then continues inline.
			bool await_suspend(std::coroutine_handle<> caller) const noexcept {
				uintptr_t expected = detail::JOB_RUNNING;
				const bool suspended = job._handle.promise().state.compare_exchange_strong(
						expected,
						reinterpret_cast<uintptr_t>(caller.address()),
						std::memory_order_release,
						std::memory_order_acquire
				);
				FLIGHT_ASSERT(suspended || expected == detail::JOB_DONE, "a Job can be awaited only once");
				return suspended;
			}
			T await_resume() { return job.result(); }
		};
		FLIGHT_ASSERT(valid(), "co_await on an empty Job");
		return Awaiter { *this };
	}
};

} //namespace flight

namespace flight::detail {

template <class T>
Job<T> JobAccess::make(std::coroutine_handle<JobPromise<T>> handle) noexcept {
	return Job<T> { handle };
}

} //namespace flight::detail

export namespace flight {

namespace detail {

// Builds a job around task and hands its first resumption to launch, which picks the thread it starts on.
template <class T, class Launch>
Job<T> start_job(Task<T> task, Launch&& launch) {
	FLIGHT_ASSERT(task.valid(), "starting a Job from an empty Task");
	JobFrame<T> frame = job_body(std::move(task));
	Job<T> job = JobAccess::make(frame.handle);
	std::forward<Launch>(launch)(std::coroutine_handle<> { frame.handle });
	return job;
}

} //namespace detail

} //namespace flight
