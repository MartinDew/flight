module;

#include <atomic>
#include <concepts>
#include <coroutine>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <functional>
#include <memory>
#include <tuple>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

#include "flight/assert.h"
#include "flight/defs.h"

export module flight:sync;

import :task;
import :job;
import :scheduler;
import :when_all;

export namespace flight {

class JobGraph;

namespace detail {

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
	Priority _priority = Priority::Normal;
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
		if (!_scheduler->enqueue_job(body, _priority))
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
		FLIGHT_ASSERT(visited == _nodes.size(), "JobGraph has a dependency cycle");
	}

	FLIGHT_API Task<void> _run(Scheduler& scheduler, Priority priority);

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
		FLIGHT_ASSERT(!_started || _remaining.load(std::memory_order_acquire) == 0, "JobGraph destroyed while running");
	}

	template <class F>
		requires std::invocable<F&>
	JobNode<detail::node_result_t<F>> add(F f) {
		FLIGHT_ASSERT(!_started, "JobGraph::add after run");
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

	// Starts the root nodes now; the Job completes when every node has run. The graph must outlive it. Every node is
	// queued at priority. Node exceptions are kept per node and rethrown by result().
	inline Job<void> run(Scheduler& scheduler, Priority priority = Priority::Normal) {
		return detail::start_job(_run(scheduler, priority), detail::ResumeInline {});
	}
};

inline void JobNodeBase::precede(const JobNodeBase& next) const {
	FLIGHT_ASSERT(_node != nullptr && next._node != nullptr, "precede on an empty JobNode");
	FLIGHT_ASSERT(_node->graph == next._node->graph, "precede between nodes of different graphs");
	FLIGHT_ASSERT(_node != next._node, "a node can't precede itself");
	FLIGHT_ASSERT(!_node->graph->_started, "precede after the graph started");
	_node->successors.push_back(next._node);
	++next._node->dependency_count;
}

template <class Promise>
std::coroutine_handle<> detail::NodeFinalAwaiter::await_suspend(std::coroutine_handle<Promise> self) noexcept {
	NodeBase& node = *self.promise().node;
	return node.graph->_on_node_done(node);
}

} //namespace flight
