#include <gtest/gtest.h>

import std;
import flight;

namespace {

using flight::Job;
using flight::JobGraph;
using flight::Scheduler;
using flight::Task;

Scheduler::Config small_pool() {
	return Scheduler::Config { .worker_count = 4 };
}

// Coroutines used by the tests ----------------------------------------------------------------------------------
// None of them knows about a scheduler: the caller decides where each one runs.

Task<int> answer() {
	co_return 42;
}

Task<int> throws() {
	throw std::runtime_error("boom");
	co_return 0;
}

Task<int> catches(Scheduler& scheduler) {
	try {
		co_return co_await scheduler.schedule(throws());
	} catch (const std::runtime_error&) {
		co_return -1;
	}
}

Task<Scheduler*> current_scheduler() {
	co_return Scheduler::current();
}

Task<std::thread::id> current_thread() {
	co_return std::this_thread::get_id();
}

Task<void> bump(std::atomic<int>& counter) {
	counter.fetch_add(1, std::memory_order_relaxed);
	co_return;
}

Task<int> square(int value) {
	co_return value* value;
}

Task<int&> pick(int& target) {
	co_return target;
}

Task<std::string> greet() {
	co_return "hello";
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

Task<std::vector<int>> squares_via_schedule(Scheduler& scheduler, int count) {
	std::vector<Job<int>> jobs;
	for (int i = 0; i < count; ++i)
		jobs.push_back(scheduler.schedule(square(i)));
	co_return co_await flight::when_all(std::move(jobs));
}

Task<std::vector<int>> squares_via_when_all(Scheduler& scheduler, int count) {
	std::vector<Task<int>> tasks;
	for (int i = 0; i < count; ++i)
		tasks.push_back(square(i));
	co_return co_await scheduler.when_all(std::move(tasks));
}

Task<void> fan_out_via_schedule(Scheduler& scheduler, std::atomic<int>& counter, int count) {
	std::vector<Job<void>> jobs;
	for (int i = 0; i < count; ++i)
		jobs.push_back(scheduler.schedule(bump(counter)));
	co_await flight::when_all(std::move(jobs));
}

Task<void> bump_via_schedule(Scheduler& scheduler, std::atomic<int>& counter) {
	co_await scheduler.schedule(bump(counter));
}

Task<void> fan_out_via_when_all(Scheduler& scheduler, std::atomic<int>& counter, int count) {
	std::vector<Task<void>> tasks;
	for (int i = 0; i < count; ++i)
		tasks.push_back(bump(counter));
	co_await scheduler.when_all(std::move(tasks));
}

// Scheduler -----------------------------------------------------------------------------------------------------

TEST(Scheduler, SyncWaitReturnsTheResult) {
	Scheduler scheduler { small_pool() };
	EXPECT_EQ(flight::wait_for_task(scheduler.schedule(answer())), 42);
}

TEST(Scheduler, SyncWaitRethrows) {
	Scheduler scheduler { small_pool() };
	EXPECT_THROW(flight::wait_for_task(scheduler.schedule(throws())), std::runtime_error);
}

TEST(Scheduler, CoAwaitRethrowsIntoTheAwaiter) {
	Scheduler scheduler { small_pool() };
	EXPECT_EQ(flight::wait_for_task(catches(scheduler)), -1);
}

TEST(Scheduler, ScheduleRunsTheTaskOnAWorker) {
	Scheduler scheduler { small_pool() };
	EXPECT_EQ(flight::wait_for_task(scheduler.schedule(current_scheduler())), &scheduler);
	EXPECT_NE(flight::wait_for_task(scheduler.schedule(current_thread())), std::this_thread::get_id());
	EXPECT_EQ(Scheduler::current(), nullptr);
}

TEST(Scheduler, UnscheduledTaskRunsOnTheCallingThread) {
	EXPECT_EQ(flight::wait_for_task(current_scheduler()), nullptr);
	EXPECT_EQ(flight::wait_for_task(current_thread()), std::this_thread::get_id());
}

TEST(Scheduler, ScheduleVoidAndReferenceResults) {
	Scheduler scheduler { small_pool() };
	std::atomic<int> counter { 0 };
	flight::wait_for_task(scheduler.schedule(bump(counter)));
	EXPECT_EQ(counter.load(), 1);
	int target = 1;
	flight::wait_for_task(scheduler.schedule(pick(target))) = 2;
	EXPECT_EQ(target, 2);
}

TEST(Scheduler, WorkerCount) {
	Scheduler one { Scheduler::Config { .worker_count = 1 } };
	EXPECT_EQ(one.worker_count(), 1u);
	Scheduler reserved_everything { Scheduler::Config { .reserved_threads = 1000 } };
	EXPECT_EQ(reserved_everything.worker_count(), 1u);
}

TEST(Scheduler, ReserveAndDropThreads) {
	Scheduler scheduler { Scheduler::Config { .worker_count = 3, .reserved_threads = 0 } };
	EXPECT_FALSE(scheduler.drop_thread());
	EXPECT_TRUE(scheduler.reserve_thread());
	EXPECT_TRUE(scheduler.reserve_thread());
	EXPECT_FALSE(scheduler.reserve_thread());
	EXPECT_EQ(scheduler.worker_count(), 1u);
	EXPECT_EQ(scheduler.reserved_threads(), 2u);
	EXPECT_TRUE(scheduler.drop_thread());
	EXPECT_TRUE(scheduler.drop_thread());
	EXPECT_EQ(scheduler.worker_count(), 3u);
	std::atomic<int> counter { 0 };
	for (int i = 0; i < 1000; ++i)
		(void)scheduler.schedule(bump(counter));
	for (int i = 0; i < 50; ++i) {
		scheduler.reserve_thread();
		scheduler.drop_thread();
	}
}

TEST(Scheduler, ReservedThreadFinishesItsJob) {
	Scheduler scheduler { Scheduler::Config { .worker_count = 2, .reserved_threads = 0 } };
	std::atomic<bool> started { false }, finished { false };
	(void)scheduler.schedule([&] {
		started = true;
		std::this_thread::sleep_for(std::chrono::milliseconds(100));
		finished = true;
	});
	while (!started)
		std::this_thread::yield();
	EXPECT_TRUE(scheduler.reserve_thread());
	EXPECT_TRUE(scheduler.drop_thread());
	while (!finished)
		std::this_thread::yield();
}

TEST(Scheduler, MillionDroppedJobsAllRun) {
	constexpr int count = 1'000'000;
	std::atomic<int> counter { 0 };
	{
		Scheduler scheduler { small_pool() };
		for (int i = 0; i < count; ++i)
			(void)scheduler.schedule(bump(counter));
	}
	EXPECT_EQ(counter.load(), count);
}

TEST(Scheduler, FullQueueOnAWorkerRunsInline) {
	Scheduler scheduler { Scheduler::Config { .worker_count = 2, .queue_capacity = 2 } };
	std::atomic<int> counter { 0 };
	flight::wait_for_task(scheduler.schedule(fan_out_via_schedule(scheduler, counter, 10'000)));
	EXPECT_EQ(counter.load(), 10'000);
}

TEST(Scheduler, FullQueueMakesExternalProducersWait) {
	std::atomic<int> counter { 0 };
	{
		Scheduler scheduler { Scheduler::Config { .worker_count = 1, .queue_capacity = 2 } };
		for (int i = 0; i < 10'000; ++i)
			(void)scheduler.schedule(bump(counter));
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
			(void)busy.schedule(bump_via_schedule(busy, counter));
	}
	EXPECT_EQ(counter.load(), 1'000);
}

// when_all ------------------------------------------------------------------------------------------------------

TEST(WhenAll, VectorKeepsResultsInOrder) {
	Scheduler scheduler { small_pool() };
	const std::vector<int> results = flight::wait_for_task(squares_via_schedule(scheduler, 10'000));
	ASSERT_EQ(results.size(), 10'000u);
	for (int i = 0; i < 10'000; ++i)
		ASSERT_EQ(results[i], i * i);
}

TEST(WhenAll, VectorOfVoid) {
	Scheduler scheduler { small_pool() };
	std::atomic<int> counter { 0 };
	flight::wait_for_task(fan_out_via_schedule(scheduler, counter, 100));
	EXPECT_EQ(counter.load(), 100);
}

TEST(WhenAll, VariadicMixesVoidAndValues) {
	Scheduler scheduler { small_pool() };
	std::atomic<int> counter { 0 };
	auto [number, nothing, text] = flight::wait_for_task(
			flight::when_all(
					scheduler.schedule(square(7)), scheduler.schedule(bump(counter)), scheduler.schedule(greet())
			)
	);
	static_assert(std::is_same_v<decltype(nothing), std::monostate>);
	EXPECT_EQ(number, 49);
	EXPECT_EQ(text, "hello");
	EXPECT_EQ(counter.load(), 1);
}

TEST(WhenAll, FreeWhenAllRunsPlainTasksOnTheAwaitingThread) {
	auto [where] = flight::wait_for_task(flight::when_all(current_scheduler()));
	EXPECT_EQ(where, nullptr);
}

// Scheduler::when_all -------------------------------------------------------------------------------------------

TEST(SchedulerWhenAll, RunsPlainTasksOnWorkers) {
	Scheduler scheduler { small_pool() };
	auto [a, b, c] =
			flight::wait_for_task(scheduler.when_all(current_scheduler(), current_scheduler(), current_scheduler()));
	EXPECT_EQ(a, &scheduler);
	EXPECT_EQ(b, &scheduler);
	EXPECT_EQ(c, &scheduler);
}

TEST(SchedulerWhenAll, RunsTasksConcurrently) {
	Scheduler scheduler { small_pool() };
	std::atomic<int> arrived { 0 };
	auto [first, second] = flight::wait_for_task(scheduler.when_all(rendezvous(arrived, 2), rendezvous(arrived, 2)));
	EXPECT_TRUE(first);
	EXPECT_TRUE(second);
}

TEST(SchedulerWhenAll, VectorKeepsResultsInOrder) {
	Scheduler scheduler { small_pool() };
	const std::vector<int> results = flight::wait_for_task(squares_via_when_all(scheduler, 10'000));
	ASSERT_EQ(results.size(), 10'000u);
	for (int i = 0; i < 10'000; ++i)
		ASSERT_EQ(results[i], i * i);
}

TEST(SchedulerWhenAll, VariadicMixesVoidAndValues) {
	Scheduler scheduler { small_pool() };
	std::atomic<int> counter { 0 };
	auto [number, nothing] = flight::wait_for_task(scheduler.when_all(square(7), bump(counter)));
	static_assert(std::is_same_v<decltype(nothing), std::monostate>);
	EXPECT_EQ(number, 49);
	EXPECT_EQ(counter.load(), 1);
}

TEST(SchedulerWhenAll, RethrowsAChildsException) {
	Scheduler scheduler { small_pool() };
	EXPECT_THROW(flight::wait_for_task(scheduler.when_all(square(2), throws())), std::runtime_error);
}

TEST(SchedulerWhenAll, FullQueueFromOffThePool) {
	Scheduler scheduler { Scheduler::Config { .worker_count = 2, .queue_capacity = 2 } };
	std::atomic<int> counter { 0 };
	flight::wait_for_task(fan_out_via_when_all(scheduler, counter, 10'000));
	EXPECT_EQ(counter.load(), 10'000);
}

TEST(SchedulerWhenAll, FullQueueOnAWorkerRunsInline) {
	Scheduler scheduler { Scheduler::Config { .worker_count = 2, .queue_capacity = 2 } };
	std::atomic<int> counter { 0 };
	flight::wait_for_task(scheduler.schedule(fan_out_via_when_all(scheduler, counter, 10'000)));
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
	flight::wait_for_task(graph.run(scheduler));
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
	auto from_task = graph.add([]() -> Task<std::string> { co_return "task"; });
	flight::wait_for_task(graph.run(scheduler));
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
	flight::wait_for_task(graph.run(scheduler));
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
	flight::wait_for_task(graph.run(scheduler));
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
	EXPECT_EQ(flight::wait_for_task(make_no_default()).value, 3);
}

TEST(TaskTypes, MoveOnlyResult) {
	EXPECT_EQ(*flight::wait_for_task(make_unique_int()), 9);
}

TEST(TaskTypes, ReferenceResult) {
	int target = 1;
	int& ref = flight::wait_for_task(pick(target));
	ref = 2;
	EXPECT_EQ(target, 2);
}

TEST(TaskTypes, ThrowingMoveConstructor) {
	EXPECT_EQ(flight::wait_for_task(make_throwing_move()).value, 4);
}

TEST(TaskTypes, UserAwaiterResumesThroughEnqueueJob) {
	Scheduler scheduler { small_pool() };
	const auto [value, current] = flight::wait_for_task(use_custom_awaiter(scheduler));
	EXPECT_EQ(value, 7);
	EXPECT_EQ(current, &scheduler);
}

TEST(TaskTypes, TaskFromMovesCallableAndArguments) {
	auto bound =
			flight::task_from([](std::unique_ptr<int> p, int add) { return *p + add; }, std::make_unique<int>(1), 2);
	EXPECT_EQ(flight::wait_for_task(std::move(bound)), 3);
}

// Job: schedule(), Scheduler::when_all() and JobGraph::run() start now ------------------------------------------

Task<void> set_flag(std::atomic<bool>& flag) {
	flag.store(true);
	co_return;
}

Task<int> after_gate(std::atomic<bool>& gate, int value) {
	while (!gate.load())
		std::this_thread::yield();
	co_return value;
}

Task<int> await_job(Job<int> job) {
	co_return co_await std::move(job);
}

Task<int> sum_jobs(std::vector<Job<int>> jobs) {
	const std::vector<int> values = co_await flight::when_all(std::move(jobs));
	co_return std::accumulate(values.begin(), values.end(), 0);
}

// Spins until flag is set, so a lazy start shows up as a timeout instead of a hang.
bool becomes_true(const std::atomic<bool>& flag) {
	const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
	while (!flag.load())
		if (std::chrono::steady_clock::now() > deadline)
			return false;
	return true;
}

TEST(Job, ScheduleStartsWithoutAwait) {
	Scheduler scheduler { small_pool() };
	std::atomic<bool> flag { false };
	Job<void> job = scheduler.schedule(set_flag(flag));
	EXPECT_TRUE(becomes_true(flag));
	flight::wait_for_task(std::move(job));
}

TEST(Job, SchedulerWhenAllStartsWithoutAwait) {
	Scheduler scheduler { small_pool() };
	std::atomic<bool> first { false }, second { false };
	auto job = scheduler.when_all(set_flag(first), set_flag(second));
	EXPECT_TRUE(becomes_true(first));
	EXPECT_TRUE(becomes_true(second));
	flight::wait_for_task(std::move(job));
}

TEST(Job, JobGraphRunStartsWithoutAwait) {
	Scheduler scheduler { small_pool() };
	std::atomic<bool> flag { false };
	JobGraph graph;
	auto root = graph.add([] {});
	auto leaf = graph.add([&] { flag.store(true); });
	root.precede(leaf);
	Job<void> job = graph.run(scheduler);
	EXPECT_TRUE(becomes_true(flag));
	flight::wait_for_task(std::move(job));
}

TEST(Job, PollFromAPlainThread) {
	Scheduler scheduler { small_pool() };
	Job<int> job = scheduler.schedule(square(6));
	while (!job.done())
		std::this_thread::yield();
	EXPECT_EQ(job.result(), 36);
}

TEST(Job, PolledResultRethrows) {
	Scheduler scheduler { small_pool() };
	Job<int> job = scheduler.schedule(throws());
	while (!job.done())
		std::this_thread::yield();
	EXPECT_THROW(job.result(), std::runtime_error);
}

TEST(Job, AwaitBeforeDone) {
	Scheduler scheduler { small_pool() };
	std::atomic<bool> gate { false };
	Job<int> awaiter = scheduler.schedule(await_job(scheduler.schedule(after_gate(gate, 5))));
	std::this_thread::sleep_for(std::chrono::milliseconds(20));
	EXPECT_FALSE(awaiter.done());
	gate.store(true);
	EXPECT_EQ(flight::wait_for_task(std::move(awaiter)), 5);
}

TEST(Job, AwaitAfterDone) {
	Scheduler scheduler { small_pool() };
	Job<int> job = scheduler.schedule(answer());
	while (!job.done())
		std::this_thread::yield();
	EXPECT_EQ(flight::wait_for_task(await_job(std::move(job))), 42);
}

TEST(Job, ResultTypes) {
	Scheduler scheduler { small_pool() };
	EXPECT_EQ(flight::wait_for_task(scheduler.schedule(make_no_default())).value, 3);
	EXPECT_EQ(*flight::wait_for_task(scheduler.schedule(make_unique_int())), 9);
	EXPECT_EQ(flight::wait_for_task(scheduler.schedule(make_throwing_move())).value, 4);
	int target = 1;
	flight::wait_for_task(scheduler.schedule(pick(target))) = 2;
	EXPECT_EQ(target, 2);
}

TEST(Job, WhenAllOverRunningJobs) {
	Scheduler scheduler { small_pool() };
	std::vector<Job<int>> jobs;
	for (int i = 1; i <= 100; ++i)
		jobs.push_back(scheduler.schedule(square(i)));
	EXPECT_EQ(flight::wait_for_task(sum_jobs(std::move(jobs))), 338'350);
}

TEST(Job, DroppedJobKeepsRunning) {
	std::atomic<int> counter { 0 };
	{
		Scheduler scheduler { small_pool() };
		for (int i = 0; i < 1'000; ++i)
			(void)scheduler.schedule(bump(counter));
	}
	EXPECT_EQ(counter.load(), 1'000);
}

Task<int> doubled(int value) {
	co_return value * 2;
}

static_assert(std::is_same_v<decltype(flight::task_from([] { return doubled(1); })), Task<int>>);

TEST(Job, ScheduleCallables) {
	Scheduler scheduler { small_pool() };
	EXPECT_EQ(flight::wait_for_task(scheduler.schedule([] { return 6 * 7; })), 42);
	EXPECT_EQ(flight::wait_for_task(scheduler.schedule([](int a, int b) { return a + b; }, 2, 3)), 5);
	EXPECT_EQ(flight::wait_for_task(scheduler.schedule(square, 4)), 16);

	std::atomic<int> counter { 0 };
	flight::wait_for_task(scheduler.schedule([](std::atomic<int>& c) { c.fetch_add(1); }, std::ref(counter)));
	EXPECT_EQ(counter.load(), 1);

	auto owned = scheduler.schedule([](std::unique_ptr<int> p) { return *p; }, std::make_unique<int>(7));
	EXPECT_EQ(flight::wait_for_task(std::move(owned)), 7);
}

TEST(Job, ScheduleCallableReturningATaskAwaitsIt) {
	Scheduler scheduler { small_pool() };
	Job<int> job = scheduler.schedule([](int value) { return doubled(value); }, 21);
	EXPECT_EQ(flight::wait_for_task(std::move(job)), 42);
	Job<Scheduler*> where = scheduler.schedule([]() -> Task<Scheduler*> { co_return Scheduler::current(); });
	EXPECT_EQ(flight::wait_for_task(std::move(where)), &scheduler);
}

TEST(JobDeathTest, DroppedJobExceptionTerminates) {
	GTEST_FLAG_SET(death_test_style, "threadsafe");
	EXPECT_DEATH(
			{
				Scheduler scheduler { small_pool() };
				(void)scheduler.schedule(throws());
			},
			"never read"
	);
}

TEST(JobDeathTest, UnreadExceptionTerminates) {
	GTEST_FLAG_SET(death_test_style, "threadsafe");
	EXPECT_DEATH(
			{
				Scheduler scheduler { small_pool() };
				Job<int> job = scheduler.schedule(throws());
				while (!job.done())
					std::this_thread::yield();
			},
			"never read"
	);
}

} //namespace
