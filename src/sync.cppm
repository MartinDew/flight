module;

#include <cstdint>

#include "flight/defs.h"

export module flight:sync;

import std;
import :assert;
import :task;
import :job;
import :scheduler;
import :when_all;

export namespace flight {

class JobGraph;

namespace detail {

// The waiter returns only at state 2, after the signaller's last access, so the atomic can live on its stack.
class SyncState {
	std::atomic<uint32_t> _state { 0 };

public:
	inline void signal() noexcept {
		_state.store(1, std::memory_order_release);
		_state.notify_one();
		_state.store(2, std::memory_order_release);
	}

	inline void wait() noexcept {
		_state.wait(0, std::memory_order_acquire);
		while (_state.load(std::memory_order_acquire) != 2) {
		}
	}
};

struct SyncWaitFinalAwaiter {
	inline bool await_ready() const noexcept { return false; }
	template <class Promise>
	void await_suspend(std::coroutine_handle<Promise> self) const noexcept {
		self.promise().state->signal();
	}
	inline void await_resume() const noexcept {}
};

struct SyncWaitTask {
	struct promise_type {
		SyncState* state = nullptr;

		inline SyncWaitTask get_return_object() noexcept {
			return SyncWaitTask { std::coroutine_handle<promise_type>::from_promise(*this) };
		}
		inline std::suspend_always initial_suspend() const noexcept { return {}; }
		inline SyncWaitFinalAwaiter final_suspend() const noexcept { return {}; }
		inline void return_void() const noexcept {}
		inline void unhandled_exception() const noexcept { std::terminate(); }
	};

	std::coroutine_handle<promise_type> handle;

	inline explicit SyncWaitTask(std::coroutine_handle<promise_type> h) noexcept : handle(h) {}
	inline SyncWaitTask(SyncWaitTask&& other) noexcept : handle(std::exchange(other.handle, {})) {}
	SyncWaitTask(const SyncWaitTask&) = delete;
	SyncWaitTask& operator=(const SyncWaitTask&) = delete;
	SyncWaitTask& operator=(SyncWaitTask&&) = delete;
	inline ~SyncWaitTask() {
		if (handle)
			handle.destroy();
	}
};

template <class T>
SyncWaitTask sync_wait_body(Task<T> task, Result<T>& result) {
	try {
		if constexpr (std::is_void_v<T>) {
			co_await std::move(task);
			result.set_value();
		}
		else
			result.set_value(co_await std::move(task));
	} catch (...) {
		result.set_exception(std::current_exception());
	}
}

// JobGraph ----------------------------------------------------------------------------------------------------------

class NodeBase {
public:
	JobGraph* graph = nullptr;
	std::size_t index = 0;
	std::coroutine_handle<> body;
	std::vector<NodeBase*> successors;
	uint32_t dependency_count = 0;
	std::atomic<uint32_t> pending { 0 };

	NodeBase() = default;
	NodeBase(const NodeBase&) = delete;
	NodeBase& operator=(const NodeBase&) = delete;
	inline virtual ~NodeBase() {
		if (body)
			body.destroy();
	}
};

template <class R>
class NodeImpl final : public NodeBase {
	static_assert(TaskResult<R>, "a JobGraph node must return void, T& or a movable, destructible T");

public:
	Result<R> result;
};

struct NodeFinalAwaiter {
	inline bool await_ready() const noexcept { return false; }
	template <class Promise>
	std::coroutine_handle<> await_suspend(std::coroutine_handle<Promise> self) noexcept;
	inline void await_resume() const noexcept {}
};

struct NodeTask {
	struct promise_type {
		NodeBase* node = nullptr;

		inline NodeTask get_return_object() noexcept {
			return NodeTask { std::coroutine_handle<promise_type>::from_promise(*this) };
		}
		inline std::suspend_always initial_suspend() const noexcept { return {}; }
		inline NodeFinalAwaiter final_suspend() const noexcept { return {}; }
		inline void return_void() const noexcept {}
		inline void unhandled_exception() const noexcept { std::terminate(); }
	};

	std::coroutine_handle<promise_type> handle;
};

template <class T>
struct UnwrapTask {
	using type = T;
};

template <class T>
struct UnwrapTask<Task<T>> {
	using type = T;
};

template <class F>
using node_result_t = typename UnwrapTask<std::invoke_result_t<F&>>::type;

template <class R, class F>
NodeTask node_body(NodeImpl<R>* node, F f) {
	using Invoked = std::invoke_result_t<F&>;
	try {
		if constexpr (!std::is_same_v<Invoked, R>) {
			if constexpr (std::is_void_v<R>) {
				co_await std::invoke(f);
				node->result.set_value();
			}
			else
				node->result.set_value(co_await std::invoke(f));
		}
		else if constexpr (std::is_void_v<R>) {
			std::invoke(f);
			node->result.set_value();
		}
		else
			node->result.set_value(std::invoke(f));
	} catch (...) {
		node->result.set_exception(std::current_exception());
	}
	co_return;
}

} //namespace detail

// Blocks the calling thread until task completes and returns its result. Never call it from a worker thread.
template <class T>
T wait_for_task(Task<T> task) {
	fassert(Scheduler::current() == nullptr, "wait_for_task would block a worker thread; co_await the task instead");
	detail::Result<T> result;
	detail::SyncState state;
	detail::SyncWaitTask waiter = detail::sync_wait_body<T>(std::move(task), result);
	waiter.handle.promise().state = &state;
	waiter.handle.resume();
	state.wait();
	return result.take();
}

// Blocks the calling thread until job is done and returns its result. Never call it from a worker thread.
template <class T>
T wait_for_task(Job<T> job) {
	fassert(Scheduler::current() == nullptr, "wait_for_task would block a worker thread; co_await the job instead");
	fassert(job.valid(), "wait_for_task on an empty Job");
	std::atomic<uintptr_t>& state = detail::JobAccess::promise(job).state;
	for (uintptr_t seen = state.load(std::memory_order_acquire); seen != detail::JOB_DONE;
		 seen = state.load(std::memory_order_acquire))
	{
		fassert(seen == detail::JOB_RUNNING, "wait_for_task on a Job a coroutine is already awaiting");
		state.wait(seen, std::memory_order_acquire);
	}
	return job.result();
}

// Awaits each argument in turn on the awaiting thread and completes when all have. Plain tasks therefore run one
// after another; Jobs from scheduler.schedule() are already running in parallel. void becomes std::monostate.
template <Awaitable... As>
Task<std::tuple<detail::when_all_value_t<await_result_t<As>>...>> when_all(As... tasks) {
	return detail::when_all_tuple(detail::ResumeInline {}, std::move(tasks)...);
}

template <Awaitable A>
auto when_all(std::vector<A> tasks) {
	return detail::when_all_vector(detail::ResumeInline {}, std::move(tasks));
}

class JobNodeBase {
protected:
	detail::NodeBase* _node = nullptr;

public:
	inline explicit JobNodeBase(detail::NodeBase* node) noexcept : _node(node) {}

	// Makes next wait for this node. Both must belong to the same graph, before it runs.
	void precede(const JobNodeBase& next) const;
};

template <class R>
class JobNode : public JobNodeBase {
public:
	using JobNodeBase::JobNodeBase;

	// Valid once the Job from the graph's run() is done. Rethrows what the node threw.
	decltype(auto) result() const { return static_cast<detail::NodeImpl<R>*>(_node)->result.get(); }
};

// Dependency graph of callables, each run on the scheduler once all its predecessors finish. Runs once.
class JobGraph {
	std::vector<std::unique_ptr<detail::NodeBase>> _nodes;
	Scheduler* _scheduler = nullptr;
	std::atomic<std::size_t> _remaining { 0 };
	std::coroutine_handle<> _awaiting;
	bool _started = false;

	friend class JobNodeBase;
	friend struct detail::NodeFinalAwaiter;

	struct RunAwaiter {
		JobGraph& graph;

		inline bool await_ready() const noexcept { return false; }
		inline bool await_suspend(std::coroutine_handle<> caller) { return graph._start(caller); }
		inline void await_resume() const noexcept {}
	};

	inline void _dispatch(std::coroutine_handle<> body) {
		if (!_scheduler->enqueue_job(body))
			body.resume();
	}

	inline void _validate_acyclic() const {
		std::vector<uint32_t> pending(_nodes.size());
		std::vector<detail::NodeBase*> ready;
		for (const auto& node : _nodes) {
			pending[node->index] = node->dependency_count;
			if (node->dependency_count == 0)
				ready.push_back(node.get());
		}
		std::size_t visited = 0;
		while (!ready.empty()) {
			detail::NodeBase* node = ready.back();
			ready.pop_back();
			++visited;
			for (detail::NodeBase* successor : node->successors)
				if (--pending[successor->index] == 0)
					ready.push_back(successor);
		}
		fassert(visited == _nodes.size(), "JobGraph has a dependency cycle");
	}

	FLIGHT_API Task<void> _run(Scheduler& scheduler);

	inline bool _start(std::coroutine_handle<> caller) {
		_awaiting = caller;
		_remaining.store(_nodes.size() + 1, std::memory_order_relaxed);
		for (const auto& node : _nodes)
			node->pending.store(node->dependency_count, std::memory_order_relaxed);
		for (const auto& node : _nodes)
			if (node->dependency_count == 0)
				_dispatch(node->body);
		return _remaining.fetch_sub(1, std::memory_order_acq_rel) != 1;
	}

	// Runs in the node's final awaiter. The first ready successor continues on this thread.
	inline std::coroutine_handle<> _on_node_done(detail::NodeBase& node) {
		std::coroutine_handle<> next;
		for (detail::NodeBase* successor : node.successors) {
			if (successor->pending.fetch_sub(1, std::memory_order_acq_rel) != 1)
				continue;
			if (!next)
				next = successor->body;
			else
				_dispatch(successor->body);
		}
		// Last access to the graph: at zero the awaiting coroutine may destroy it.
		if (_remaining.fetch_sub(1, std::memory_order_acq_rel) == 1)
			return _awaiting;
		return next ? next : std::noop_coroutine();
	}

public:
	JobGraph() = default;
	JobGraph(const JobGraph&) = delete;
	JobGraph& operator=(const JobGraph&) = delete;
	inline ~JobGraph() {
		fassert(!_started || _remaining.load(std::memory_order_acquire) == 0, "JobGraph destroyed while running");
	}

	template <class F>
		requires std::invocable<F&>
	JobNode<detail::node_result_t<F>> add(F f) {
		fassert(!_started, "JobGraph::add after run");
		using R = detail::node_result_t<F>;
		auto node = std::make_unique<detail::NodeImpl<R>>();
		node->graph = this;
		node->index = _nodes.size();
		detail::NodeTask body = detail::node_body<R>(node.get(), std::move(f));
		body.handle.promise().node = node.get();
		node->body = body.handle;
		JobNode<R> handle { node.get() };
		_nodes.push_back(std::move(node));
		return handle;
	}

	inline std::size_t size() const noexcept { return _nodes.size(); }

	// Starts the root nodes now; the Job completes when every node has run. The graph must outlive it.
	// Node exceptions are kept per node and rethrown by result().
	inline Job<void> run(Scheduler& scheduler) { return detail::start_job(_run(scheduler), detail::ResumeInline {}); }
};

inline void JobNodeBase::precede(const JobNodeBase& next) const {
	fassert(_node != nullptr && next._node != nullptr, "precede on an empty JobNode");
	fassert(_node->graph == next._node->graph, "precede between nodes of different graphs");
	fassert(_node != next._node, "a node can't precede itself");
	fassert(!_node->graph->_started, "precede after the graph started");
	_node->successors.push_back(next._node);
	++next._node->dependency_count;
}

template <class Promise>
std::coroutine_handle<> detail::NodeFinalAwaiter::await_suspend(std::coroutine_handle<Promise> self) noexcept {
	NodeBase& node = *self.promise().node;
	return node.graph->_on_node_done(node);
}

} //namespace flight
