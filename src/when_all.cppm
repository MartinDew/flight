module;

#include <atomic>
#include <coroutine>
#include <cstddef>
#include <functional>
#include <tuple>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

export module flight:when_all;

import :task;

export namespace flight::detail {

struct WhenAllLatch {
	// One count per child plus one for the parent, so no child can resume the parent before it has suspended.
	std::atomic<std::size_t> count;
	std::coroutine_handle<> awaiting;

	inline explicit WhenAllLatch(std::size_t children) noexcept : count(children + 1) {}
};

template <class T>
struct WhenAllChild {
	struct promise_type : PromiseResult<T> {
		WhenAllLatch* latch = nullptr;

		WhenAllChild get_return_object() noexcept {
			return WhenAllChild { std::coroutine_handle<promise_type>::from_promise(*this) };
		}
		std::suspend_always initial_suspend() const noexcept { return {}; }
		auto final_suspend() const noexcept {
			struct Awaiter {
				bool await_ready() const noexcept { return false; }
				std::coroutine_handle<> await_suspend(std::coroutine_handle<promise_type> self) const noexcept {
					WhenAllLatch* latch = self.promise().latch;
					if (latch->count.fetch_sub(1, std::memory_order_acq_rel) == 1)
						return latch->awaiting;
					return std::noop_coroutine();
				}
				void await_resume() const noexcept {}
			};
			return Awaiter {};
		}
	};

	std::coroutine_handle<promise_type> handle;

	explicit WhenAllChild(std::coroutine_handle<promise_type> h) noexcept : handle(h) {}
	WhenAllChild(WhenAllChild&& other) noexcept : handle(std::exchange(other.handle, {})) {}
	WhenAllChild(const WhenAllChild&) = delete;
	WhenAllChild& operator=(const WhenAllChild&) = delete;
	WhenAllChild& operator=(WhenAllChild&&) = delete;
	~WhenAllChild() {
		if (handle)
			handle.destroy();
	}

	// Returns the handle to start; whoever resumes it picks the thread the child runs on.
	std::coroutine_handle<> bind(WhenAllLatch& latch) {
		handle.promise().latch = &latch;
		return handle;
	}

	auto take() {
		if constexpr (std::is_void_v<T>) {
			handle.promise().result.take();
			return std::monostate {};
		}
		else if constexpr (std::is_lvalue_reference_v<T>)
			return std::ref(handle.promise().result.take());
		else
			return handle.promise().result.take();
	}
};

template <Awaitable A>
WhenAllChild<await_result_t<A>> make_when_all_child(A awaitable) {
	co_return co_await std::move(awaitable);
}

template <class Start>
struct WhenAllAwaiter {
	WhenAllLatch& latch;
	Start start;

	bool await_ready() const noexcept { return false; }
	bool await_suspend(std::coroutine_handle<> parent) {
		latch.awaiting = parent;
		start();
		return latch.count.fetch_sub(1, std::memory_order_acq_rel) != 1;
	}
	void await_resume() const noexcept {}
};

template <class Start>
WhenAllAwaiter<Start> make_when_all_awaiter(WhenAllLatch& latch, Start start) {
	return WhenAllAwaiter<Start> { latch, std::move(start) };
}

template <class T>
using when_all_value_t = std::conditional_t<
		std::is_void_v<T>,
		std::monostate,
		std::conditional_t<std::is_lvalue_reference_v<T>, std::reference_wrapper<std::remove_reference_t<T>>, T>>;

template <class A>
std::vector<WhenAllChild<await_result_t<A>>> make_when_all_children(std::vector<A>& tasks) {
	std::vector<WhenAllChild<await_result_t<A>>> children;
	children.reserve(tasks.size());
	for (A& task : tasks)
		children.push_back(make_when_all_child(std::move(task)));
	return children;
}

// Launch policy that runs each child on the awaiting thread until the child first suspends.
struct ResumeInline {
	inline void operator()(std::coroutine_handle<> child) const { child.resume(); }
};

template <class Launch, Awaitable... As>
Task<std::tuple<when_all_value_t<await_result_t<As>>...>> when_all_tuple(Launch launch, As... tasks) {
	WhenAllLatch latch { sizeof...(As) };
	std::tuple<WhenAllChild<await_result_t<As>>...> children { make_when_all_child(std::move(tasks))... };
	co_await make_when_all_awaiter(latch, [&] {
		std::apply([&](auto&... child) { (launch(child.bind(latch)), ...); }, children);
	});
	co_return std::apply(
			[](auto&... child) { return std::tuple<when_all_value_t<await_result_t<As>>...> { child.take()... }; },
			children
	);
}

template <class Launch, class A>
Task<void> when_all_void(Launch launch, std::vector<A> tasks) {
	WhenAllLatch latch { tasks.size() };
	std::vector<WhenAllChild<void>> children = make_when_all_children(tasks);
	co_await make_when_all_awaiter(latch, [&] {
		for (WhenAllChild<void>& child : children)
			launch(child.bind(latch));
	});
	for (WhenAllChild<void>& child : children)
		child.take();
}

template <class T, class Launch, class A>
Task<std::vector<when_all_value_t<T>>> when_all_values(Launch launch, std::vector<A> tasks) {
	WhenAllLatch latch { tasks.size() };
	std::vector<WhenAllChild<T>> children = make_when_all_children(tasks);
	co_await make_when_all_awaiter(latch, [&] {
		for (WhenAllChild<T>& child : children)
			launch(child.bind(latch));
	});
	std::vector<when_all_value_t<T>> results;
	results.reserve(children.size());
	for (WhenAllChild<T>& child : children)
		results.push_back(child.take());
	co_return results;
}

template <class Launch, Awaitable A>
auto when_all_vector(Launch launch, std::vector<A> tasks) {
	using T = await_result_t<A>;
	if constexpr (std::is_void_v<T>)
		return when_all_void(std::move(launch), std::move(tasks));
	else
		return when_all_values<T>(std::move(launch), std::move(tasks));
}

} //namespace flight::detail
