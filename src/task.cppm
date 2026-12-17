module;

#include <concepts>
#include <coroutine>
#include <exception>
#include <functional>
#include <memory>
#include <type_traits>
#include <utility>

#include "flight/assert.h"

export module flight:task;

export namespace flight {

// void, lvalue references, and movable destructible object types; the result lives in the coroutine frame.
template <class T>
concept TaskResult = std::same_as<T, void> || std::is_lvalue_reference_v<T> ||
		(std::is_object_v<T> && !std::is_array_v<T> && !std::is_abstract_v<T> && std::is_move_constructible_v<T> &&
		 std::is_destructible_v<T>);

template <class T = void>
class Task;

namespace detail {

template <class T>
class Result {
	union {
		T _value;
	};
	std::exception_ptr _exception;
	bool _has_value = false;

public:
	Result() noexcept {}
	Result(const Result&) = delete;
	Result& operator=(const Result&) = delete;
	~Result() {
		if (_has_value)
			std::destroy_at(std::addressof(_value));
	}

	template <class U>
	void set_value(U&& value) {
		std::construct_at(std::addressof(_value), std::forward<U>(value));
		_has_value = true;
	}

	void set_exception(std::exception_ptr exception) noexcept { _exception = std::move(exception); }
	bool has_exception() const noexcept { return static_cast<bool>(_exception); }

	T& get() & {
		if (_exception)
			std::rethrow_exception(_exception);
		FLIGHT_ASSERT(_has_value, "Result read before the task completed");
		return _value;
	}

	T take() { return std::move(get()); }
};

template <class T>
class Result<T&> {
	T* _value = nullptr;
	std::exception_ptr _exception;

public:
	void set_value(T& value) noexcept { _value = std::addressof(value); }
	void set_exception(std::exception_ptr exception) noexcept { _exception = std::move(exception); }
	bool has_exception() const noexcept { return static_cast<bool>(_exception); }

	T& get() {
		if (_exception)
			std::rethrow_exception(_exception);
		FLIGHT_ASSERT(_value != nullptr, "Result read before the task completed");
		return *_value;
	}

	T& take() { return get(); }
};

template <>
class Result<void> {
	std::exception_ptr _exception;

public:
	inline void set_value() noexcept {}
	inline void set_exception(std::exception_ptr exception) noexcept { _exception = std::move(exception); }
	inline bool has_exception() const noexcept { return static_cast<bool>(_exception); }

	inline void get() {
		if (_exception)
			std::rethrow_exception(_exception);
	}

	inline void take() { get(); }
};

// Gives a promise return_value/return_void that forward into its Result.
template <class T>
struct PromiseResult {
	Result<T> result;

	template <class U = T>
		requires std::convertible_to<U&&, T>
	void return_value(U&& value) {
		result.set_value(std::forward<U>(value));
	}

	void unhandled_exception() noexcept { result.set_exception(std::current_exception()); }
};

template <>
struct PromiseResult<void> {
	Result<void> result;

	inline void return_void() noexcept {}
	inline void unhandled_exception() noexcept { result.set_exception(std::current_exception()); }
};

template <class T>
struct TaskPromise : PromiseResult<T> {
	std::coroutine_handle<> continuation = std::noop_coroutine();

	struct FinalAwaiter {
		bool await_ready() const noexcept { return false; }
		std::coroutine_handle<> await_suspend(std::coroutine_handle<TaskPromise> self) noexcept {
			return self.promise().continuation;
		}
		void await_resume() const noexcept {}
	};

	Task<T> get_return_object() noexcept;
	std::suspend_always initial_suspend() const noexcept { return {}; }
	FinalAwaiter final_suspend() const noexcept { return {}; }
};

} //namespace detail

// Lazy coroutine: nothing runs until it is awaited or its handle is resumed. Owns its frame.
template <class T>
class [[nodiscard]] Task {
	static_assert(!std::is_rvalue_reference_v<T>, "Task<T&&> is not supported; return T by value instead");
	static_assert(
			TaskResult<T>,
			"Task<T> needs a movable, destructible T (or void / T&); wrap non-movable types in std::unique_ptr"
	);

public:
	using promise_type = detail::TaskPromise<T>;
	using Handle = std::coroutine_handle<promise_type>;

private:
	Handle _handle;

	void _destroy() noexcept {
		if (_handle)
			_handle.destroy();
	}

public:
	Task() noexcept = default;
	explicit Task(Handle handle) noexcept : _handle(handle) {}
	Task(Task&& other) noexcept : _handle(std::exchange(other._handle, {})) {}
	Task& operator=(Task&& other) noexcept {
		if (this != &other) {
			_destroy();
			_handle = std::exchange(other._handle, {});
		}
		return *this;
	}
	Task(const Task&) = delete;
	Task& operator=(const Task&) = delete;
	~Task() { _destroy(); }

	bool valid() const noexcept { return static_cast<bool>(_handle); }
	bool done() const noexcept { return _handle && _handle.done(); }
	Handle handle() const noexcept { return _handle; }
	[[nodiscard]] Handle release() noexcept { return std::exchange(_handle, {}); }

	auto operator co_await() && noexcept {
		struct Awaiter {
			Handle handle;

			bool await_ready() const noexcept { return handle.done(); }
			std::coroutine_handle<> await_suspend(std::coroutine_handle<> caller) noexcept {
				handle.promise().continuation = caller;
				return handle;
			}
			decltype(auto) await_resume() { return handle.promise().result.take(); }
		};
		FLIGHT_ASSERT(valid(), "co_await on an empty Task");
		return Awaiter { _handle };
	}
};

template <class T>
Task<T> detail::TaskPromise<T>::get_return_object() noexcept {
	return Task<T> { std::coroutine_handle<TaskPromise>::from_promise(*this) };
}

namespace detail {

template <class A>
concept DirectAwaiter = requires(A& a, std::coroutine_handle<> h) {
	{ a.await_ready() } -> std::convertible_to<bool>;
	a.await_suspend(h);
	a.await_resume();
};

template <class A>
concept HasMemberCoAwait = requires(A&& a) {
	{ std::forward<A>(a).operator co_await() } -> DirectAwaiter;
};

template <class A>
concept HasFreeCoAwait = requires(A&& a) {
	{ operator co_await(std::forward<A>(a)) } -> DirectAwaiter;
};

template <class A>
decltype(auto) get_awaiter(A&& awaitable) {
	if constexpr (HasMemberCoAwait<A>)
		return std::forward<A>(awaitable).operator co_await();
	else if constexpr (HasFreeCoAwait<A>)
		return operator co_await(std::forward<A>(awaitable));
	else
		return std::forward<A>(awaitable);
}

} //namespace detail

// Anything a Task can co_await: an awaiter, or a type with a member or free operator co_await.
template <class A>
concept Awaitable = detail::DirectAwaiter<A> || detail::HasMemberCoAwait<A> || detail::HasFreeCoAwait<A>;

template <Awaitable A>
using await_result_t =
		decltype(std::declval<std::remove_reference_t<decltype(detail::get_awaiter(std::declval<A>()))>&>()
						 .await_resume());

namespace detail {

template <class T>
struct UnwrapTask {
	using type = T;
	static constexpr bool is_task = false;
};

template <class T>
struct UnwrapTask<Task<T>> {
	using type = T;
	static constexpr bool is_task = true;
};

} //namespace detail

// Moves f and its arguments into the frame, so nothing dangles the way lambda captures can.
// A callable that returns a Task is awaited, so task_from never yields a Task<Task<T>>.
template <class F, class... Args>
	requires std::invocable<F, Args...>
Task<typename detail::UnwrapTask<std::invoke_result_t<F, Args...>>::type> task_from(F f, Args... args) {
	if constexpr (detail::UnwrapTask<std::invoke_result_t<F, Args...>>::is_task)
		co_return co_await std::invoke(std::move(f), std::move(args)...);
	else
		co_return std::invoke(std::move(f), std::move(args)...);
}

} //namespace flight
