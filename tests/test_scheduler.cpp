#include <gtest/gtest.h>

import std;
import flight;

namespace {

using flight::JobGraph;
using flight::Scheduler;
using flight::Task;

Scheduler::Config small_pool() {
	return Scheduler::Config { .worker_count = 4 };
}

// Coroutines used by the tests ----------------------------------------------------------------------------------

Task<int> answer(Scheduler& scheduler) {
	co_await scheduler.schedule();
	co_return 42;
}

Task<int> throws_after_hop(Scheduler& scheduler) {
	co_await scheduler.schedule();
	throw std::runtime_error("boom");
}

Task<int> catches(Scheduler& scheduler) {
	try {
		co_return co_await throws_after_hop(scheduler);
	} catch (const std::runtime_error&) {
		co_return -1;
	}
}

Task<Scheduler*> scheduler_after_hop(Scheduler& scheduler) {
	co_await scheduler.schedule();
	co_return Scheduler::current();
}

Task<std::thread::id> thread_after_hop(Scheduler& scheduler) {
	co_await scheduler.schedule();
	co_return std::this_thread::get_id();
}

Task<void> bump(std::atomic<int>& counter) {
	counter.fetch_add(1, std::memory_order_relaxed);
	co_return;
}

Task<int> square(Scheduler& scheduler, int value) {
	co_await scheduler.schedule();
	const int result = value * value;
	co_return result;
}

Task<void> hop(Scheduler& scheduler, std::atomic<int>& counter) {
	co_await scheduler.schedule();
	counter.fetch_add(1);
}

Task<std::string> greet(Scheduler& scheduler) {
	co_await scheduler.schedule();
	co_return "hello";
}

Task<std::vector<int>> squares(Scheduler& scheduler, int count) {
	std::vector<Task<int>> tasks;
	for (int i = 0; i < count; ++i)
		tasks.push_back(square(scheduler, i));
	co_return co_await flight::when_all(std::move(tasks));
}

Task<void> fan_out(Scheduler& scheduler, std::atomic<int>& counter, int count, bool from_worker) {
	if (from_worker)
		co_await scheduler.schedule();
	std::vector<Task<void>> tasks;
	for (int i = 0; i < count; ++i)
		tasks.push_back(hop(scheduler, counter));
	co_await flight::when_all(std::move(tasks));
}

Task<Scheduler*> current_scheduler() {
	co_return Scheduler::current();
}

Task<int> plain_square(int value) {
	co_return value* value;
}

Task<int> plain_throw() {
	throw std::runtime_error("boom");
	co_return 0;
}

// Finishes only once `expected` tasks are inside it at the same time, so it reports false if they ran one by one.
Task<bool> rendezvous(std::atomic<int>& arrived, int expected) {
	arrived.fetch_add(1);
	const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
	while (arrived.load() < expected)
		if (std::chrono::steady_clock::now() > deadline)
			co_return false;
	co_return true;
}

Task<std::vector<int>> plain_squares(Scheduler& scheduler, int count) {
	std::vector<Task<int>> tasks;
	for (int i = 0; i < count; ++i)
		tasks.push_back(plain_square(i));
	co_return co_await scheduler.when_all(std::move(tasks));
}

Task<void> plain_fan_out(Scheduler& scheduler, std::atomic<int>& counter, int count, bool from_worker) {
	if (from_worker)
		co_await scheduler.schedule();
	std::vector<Task<void>> tasks;
	for (int i = 0; i < count; ++i)
		tasks.push_back(bump(counter));
	co_await scheduler.when_all(std::move(tasks));
}

// Scheduler -----------------------------------------------------------------------------------------------------

TEST(Scheduler, SyncWaitReturnsTheResult) {
	Scheduler scheduler { small_pool() };
	EXPECT_EQ(flight::sync_wait(answer(scheduler)), 42);
}

TEST(Scheduler, SyncWaitRethrows) {
	Scheduler scheduler { small_pool() };
	EXPECT_THROW(flight::sync_wait(throws_after_hop(scheduler)), std::runtime_error);
}

TEST(Scheduler, CoAwaitRethrowsIntoTheAwaiter) {
	Scheduler scheduler { small_pool() };
	EXPECT_EQ(flight::sync_wait(catches(scheduler)), -1);
}

TEST(Scheduler, ScheduleResumesOnAWorker) {
	Scheduler scheduler { small_pool() };
	EXPECT_EQ(flight::sync_wait(scheduler_after_hop(scheduler)), &scheduler);
	EXPECT_NE(flight::sync_wait(thread_after_hop(scheduler)), std::this_thread::get_id());
	EXPECT_EQ(Scheduler::current(), nullptr);
}

TEST(Scheduler, WorkerCount) {
	Scheduler one { Scheduler::Config { .worker_count = 1 } };
	EXPECT_EQ(one.worker_count(), 1u);
	Scheduler reserved_everything { Scheduler::Config { .reserved_threads = 1000 } };
	EXPECT_EQ(reserved_everything.worker_count(), 1u);
}

TEST(Scheduler, MillionSpawnsAllRun) {
	constexpr int count = 1'000'000;
	std::atomic<int> counter { 0 };
	{
		Scheduler scheduler { small_pool() };
		for (int i = 0; i < count; ++i)
			scheduler.spawn(bump(counter));
	}
	EXPECT_EQ(counter.load(), count);
}

TEST(Scheduler, FullQueueOnAWorkerRunsInline) {
	Scheduler scheduler { Scheduler::Config { .worker_count = 2, .queue_capacity = 2 } };
	std::atomic<int> counter { 0 };
	flight::sync_wait(fan_out(scheduler, counter, 10'000, true));
	EXPECT_EQ(counter.load(), 10'000);
}

TEST(Scheduler, FullQueueMakesExternalProducersWait) {
	std::atomic<int> counter { 0 };
	{
		Scheduler scheduler { Scheduler::Config { .worker_count = 1, .queue_capacity = 2 } };
		for (int i = 0; i < 10'000; ++i)
			scheduler.spawn(bump(counter));
	}
	EXPECT_EQ(counter.load(), 10'000);
}

TEST(Scheduler, DestroyWhileIdle) {
	Scheduler idle { small_pool() };
	std::this_thread::sleep_for(std::chrono::milliseconds(20));
}

TEST(Scheduler, DestroyWhileBusyDrainsTheQueue) {
	std::atomic<int> counter { 0 };
	{
		Scheduler busy { small_pool() };
		for (int i = 0; i < 1'000; ++i)
			busy.spawn(hop(busy, counter));
	}
	EXPECT_EQ(counter.load(), 1'000);
}

// when_all ------------------------------------------------------------------------------------------------------

TEST(WhenAll, VectorKeepsResultsInOrder) {
	Scheduler scheduler { small_pool() };
	const std::vector<int> results = flight::sync_wait(squares(scheduler, 10'000));
	ASSERT_EQ(results.size(), 10'000u);
	for (int i = 0; i < 10'000; ++i)
		ASSERT_EQ(results[i], i * i);
}

TEST(WhenAll, VectorOfVoid) {
	Scheduler scheduler { small_pool() };
	std::atomic<int> counter { 0 };
	flight::sync_wait(fan_out(scheduler, counter, 100, false));
	EXPECT_EQ(counter.load(), 100);
}

TEST(WhenAll, VariadicMixesVoidAndValues) {
	Scheduler scheduler { small_pool() };
	std::atomic<int> counter { 0 };
	auto [number, nothing, text] =
			flight::sync_wait(flight::when_all(square(scheduler, 7), hop(scheduler, counter), greet(scheduler)));
	static_assert(std::is_same_v<decltype(nothing), std::monostate>);
	EXPECT_EQ(number, 49);
	EXPECT_EQ(text, "hello");
	EXPECT_EQ(counter.load(), 1);
}

TEST(WhenAll, FreeWhenAllRunsPlainTasksOnTheAwaitingThread) {
	auto [where] = flight::sync_wait(flight::when_all(current_scheduler()));
	EXPECT_EQ(where, nullptr);
}

// Scheduler::when_all -------------------------------------------------------------------------------------------

TEST(SchedulerWhenAll, RunsPlainTasksOnWorkers) {
	Scheduler scheduler { small_pool() };
	auto [a, b, c] =
			flight::sync_wait(scheduler.when_all(current_scheduler(), current_scheduler(), current_scheduler()));
	EXPECT_EQ(a, &scheduler);
	EXPECT_EQ(b, &scheduler);
	EXPECT_EQ(c, &scheduler);
}

TEST(SchedulerWhenAll, RunsTasksConcurrently) {
	Scheduler scheduler { small_pool() };
	std::atomic<int> arrived { 0 };
	auto [first, second] = flight::sync_wait(scheduler.when_all(rendezvous(arrived, 2), rendezvous(arrived, 2)));
	EXPECT_TRUE(first);
	EXPECT_TRUE(second);
}

TEST(SchedulerWhenAll, VectorKeepsResultsInOrder) {
	Scheduler scheduler { small_pool() };
	const std::vector<int> results = flight::sync_wait(plain_squares(scheduler, 10'000));
	ASSERT_EQ(results.size(), 10'000u);
	for (int i = 0; i < 10'000; ++i)
		ASSERT_EQ(results[i], i * i);
}

TEST(SchedulerWhenAll, VariadicMixesVoidAndValues) {
	Scheduler scheduler { small_pool() };
	std::atomic<int> counter { 0 };
	auto [number, nothing] = flight::sync_wait(scheduler.when_all(plain_square(7), bump(counter)));
	static_assert(std::is_same_v<decltype(nothing), std::monostate>);
	EXPECT_EQ(number, 49);
	EXPECT_EQ(counter.load(), 1);
}

TEST(SchedulerWhenAll, RethrowsAChildsException) {
	Scheduler scheduler { small_pool() };
	EXPECT_THROW(flight::sync_wait(scheduler.when_all(plain_square(2), plain_throw())), std::runtime_error);
}

TEST(SchedulerWhenAll, FullQueueFromOffThePool) {
	Scheduler scheduler { Scheduler::Config { .worker_count = 2, .queue_capacity = 2 } };
	std::atomic<int> counter { 0 };
	flight::sync_wait(plain_fan_out(scheduler, counter, 10'000, false));
	EXPECT_EQ(counter.load(), 10'000);
}

TEST(SchedulerWhenAll, FullQueueOnAWorkerRunsInline) {
	Scheduler scheduler { Scheduler::Config { .worker_count = 2, .queue_capacity = 2 } };
	std::atomic<int> counter { 0 };
	flight::sync_wait(plain_fan_out(scheduler, counter, 10'000, true));
	EXPECT_EQ(counter.load(), 10'000);
}

// JobGraph ------------------------------------------------------------------------------------------------------

TEST(JobGraph, DiamondRunsInDependencyOrder) {
	Scheduler scheduler { small_pool() };
	std::atomic<int> clock { 0 };
	std::array<int, 4> order {};
	JobGraph graph;
	auto a = graph.add([&] { order[0] = clock.fetch_add(1); });
	auto b = graph.add([&] { order[1] = clock.fetch_add(1); });
	auto c = graph.add([&] { order[2] = clock.fetch_add(1); });
	auto d = graph.add([&] { order[3] = clock.fetch_add(1); });
	a.precede(b);
	a.precede(c);
	b.precede(d);
	c.precede(d);
	flight::sync_wait(graph.run(scheduler));
	EXPECT_LT(order[0], order[1]);
	EXPECT_LT(order[0], order[2]);
	EXPECT_LT(order[1], order[3]);
	EXPECT_LT(order[2], order[3]);
	EXPECT_EQ(clock.load(), 4);
}

TEST(JobGraph, NodeResults) {
	Scheduler scheduler { small_pool() };
	JobGraph graph;
	auto value = graph.add([] { return 21; });
	auto unique = graph.add([owned = std::make_unique<int>(5)] { return *owned * 2; });
	auto from_task = graph.add([&scheduler]() -> Task<std::string> {
		co_await scheduler.schedule();
		co_return "task";
	});
	flight::sync_wait(graph.run(scheduler));
	EXPECT_EQ(value.result(), 21);
	EXPECT_EQ(unique.result(), 10);
	EXPECT_EQ(from_task.result(), "task");
}

TEST(JobGraph, ResultRethrowsTheNodesException) {
	Scheduler scheduler { small_pool() };
	JobGraph graph;
	auto before = graph.add([] {});
	auto failing = graph.add([]() -> int { throw std::logic_error("node failed"); });
	before.precede(failing);
	flight::sync_wait(graph.run(scheduler));
	EXPECT_THROW(failing.result(), std::logic_error);
}

TEST(JobGraph, SinkSeesEveryPredecessor) {
	Scheduler scheduler { small_pool() };
	std::atomic<int> counter { 0 };
	JobGraph graph;
	auto root = graph.add([] {});
	auto sink = graph.add([&] { return counter.load(); });
	for (int i = 0; i < 1'000; ++i) {
		auto middle = graph.add([&] { counter.fetch_add(1); });
		root.precede(middle);
		middle.precede(sink);
	}
	flight::sync_wait(graph.run(scheduler));
	EXPECT_EQ(sink.result(), 1'000);
}

// Task result and parameter types -------------------------------------------------------------------------------

struct NoDefault {
	int value;
	explicit NoDefault(int v) : value(v) {}
};

struct ThrowingMove {
	int value = 0;
	explicit ThrowingMove(int v) : value(v) {}
	ThrowingMove(ThrowingMove&& other) noexcept(false) : value(other.value) {}
};

Task<NoDefault> make_no_default() {
	co_return NoDefault { 3 };
}

Task<std::unique_ptr<int>> make_unique_int() {
	co_return std::make_unique<int>(9);
}

Task<int&> pick(int& target) {
	co_return target;
}

Task<ThrowingMove> make_throwing_move() {
	co_return ThrowingMove { 4 };
}

// A user awaiter that hands the coroutine to the pool itself.
struct ViaPool {
	Scheduler& scheduler;
	bool await_ready() const noexcept { return false; }
	void await_suspend(std::coroutine_handle<> h) const { (void)scheduler.enqueue_job(h); }
	int await_resume() const noexcept { return 7; }
};

static_assert(flight::Awaitable<ViaPool>);
static_assert(std::is_same_v<flight::await_result_t<ViaPool>, int>);
static_assert(std::is_same_v<flight::await_result_t<Task<int&>>, int&>);

Task<std::pair<int, Scheduler*>> use_custom_awaiter(Scheduler& scheduler) {
	const int seven = co_await ViaPool { scheduler };
	co_return std::pair { seven, Scheduler::current() };
}

TEST(TaskTypes, NoDefaultConstructor) {
	EXPECT_EQ(flight::sync_wait(make_no_default()).value, 3);
}

TEST(TaskTypes, MoveOnlyResult) {
	EXPECT_EQ(*flight::sync_wait(make_unique_int()), 9);
}

TEST(TaskTypes, ReferenceResult) {
	int target = 1;
	int& ref = flight::sync_wait(pick(target));
	ref = 2;
	EXPECT_EQ(target, 2);
}

TEST(TaskTypes, ThrowingMoveConstructor) {
	EXPECT_EQ(flight::sync_wait(make_throwing_move()).value, 4);
}

TEST(TaskTypes, UserAwaiterResumesThroughEnqueueJob) {
	Scheduler scheduler { small_pool() };
	const auto [value, current] = flight::sync_wait(use_custom_awaiter(scheduler));
	EXPECT_EQ(value, 7);
	EXPECT_EQ(current, &scheduler);
}

TEST(TaskTypes, TaskFromMovesCallableAndArguments) {
	auto bound =
			flight::task_from([](std::unique_ptr<int> p, int add) { return *p + add; }, std::make_unique<int>(1), 2);
	EXPECT_EQ(flight::sync_wait(std::move(bound)), 3);
}

} //namespace
