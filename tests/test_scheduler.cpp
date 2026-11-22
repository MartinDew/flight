import std;
import flight;

namespace {

int failures = 0;

void check(bool condition, const char* message) {
	if (!condition) {
		std::cerr << "FAIL: " << message << '\n';
		++failures;
	}
}

using flight::JobGraph;
using flight::Scheduler;
using flight::Task;

Scheduler::Config small_pool() {
	return Scheduler::Config { .worker_count = 4 };
}

// Basics --------------------------------------------------------------------------------------------------------

Task<int> answer(Scheduler& scheduler) {
	co_await scheduler.schedule();
	co_return 42;
}

void test_result() {
	Scheduler scheduler { small_pool() };
	check(flight::sync_wait(answer(scheduler)) == 42, "sync_wait returns the task's value");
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

void test_exceptions() {
	Scheduler scheduler { small_pool() };
	bool caught = false;
	try {
		flight::sync_wait(throws_after_hop(scheduler));
	} catch (const std::runtime_error& error) {
		caught = std::string_view(error.what()) == "boom";
	}
	check(caught, "sync_wait rethrows the task's exception");
	check(flight::sync_wait(catches(scheduler)) == -1, "co_await rethrows into the awaiting coroutine");
}

Task<bool> runs_on_worker(Scheduler& scheduler) {
	const std::thread::id caller = std::this_thread::get_id();
	co_await scheduler.schedule();
	co_return Scheduler::current() == &scheduler&& std::this_thread::get_id() != caller;
}

void test_hops_to_worker() {
	Scheduler scheduler { small_pool() };
	check(flight::sync_wait(runs_on_worker(scheduler)), "schedule() resumes on one of the scheduler's workers");
	check(Scheduler::current() == nullptr, "current() is null off the pool");
}

void test_worker_count() {
	Scheduler one { Scheduler::Config { .worker_count = 1 } };
	check(one.worker_count() == 1, "explicit worker_count is honoured");
	Scheduler automatic { Scheduler::Config { .reserved_threads = 1000 } };
	check(automatic.worker_count() == 1, "reserving more threads than exist still leaves one worker");
}

// Load ----------------------------------------------------------------------------------------------------------

Task<void> bump(std::atomic<int>& counter) {
	counter.fetch_add(1, std::memory_order_relaxed);
	co_return;
}

void test_many_spawns() {
	constexpr int count = 1'000'000;
	std::atomic<int> counter { 0 };
	{
		Scheduler scheduler { small_pool() };
		for (int i = 0; i < count; ++i)
			scheduler.spawn(bump(counter));
	}
	check(counter.load() == count, "every spawned task runs before the scheduler finishes destruction");
}

Task<int> square(Scheduler& scheduler, int value) {
	co_await scheduler.schedule();
	co_return value* value;
}

Task<long long> sum_of_squares(Scheduler& scheduler, int count) {
	std::vector<Task<int>> tasks;
	for (int i = 0; i < count; ++i)
		tasks.push_back(square(scheduler, i));
	std::vector<int> squares = co_await flight::when_all(std::move(tasks));
	long long total = 0;
	for (int value : squares)
		total += value;
	co_return total;
}

void test_when_all_vector() {
	Scheduler scheduler { small_pool() };
	constexpr int count = 10'000;
	long long expected = 0;
	for (long long i = 0; i < count; ++i)
		expected += i * i;
	check(flight::sync_wait(sum_of_squares(scheduler, count)) == expected, "when_all(vector) keeps every result");
}

Task<void> hop(Scheduler& scheduler, std::atomic<int>& counter) {
	co_await scheduler.schedule();
	counter.fetch_add(1);
}

Task<std::string> greet(Scheduler& scheduler) {
	co_await scheduler.schedule();
	co_return "hello";
}

Task<bool> mixed(Scheduler& scheduler) {
	std::atomic<int> counter { 0 };
	std::vector<Task<void>> voids;
	for (int i = 0; i < 100; ++i)
		voids.push_back(hop(scheduler, counter));
	co_await flight::when_all(std::move(voids));
	auto [number, nothing, text] =
			co_await flight::when_all(square(scheduler, 7), hop(scheduler, counter), greet(scheduler));
	static_assert(std::is_same_v<decltype(nothing), std::monostate>);
	co_return number == 49 && text == "hello" && counter.load() == 101;
}

void test_when_all_mixed() {
	Scheduler scheduler { small_pool() };
	check(flight::sync_wait(mixed(scheduler)), "variadic when_all mixes void and value tasks in order");
}

Task<void> fan_out_from_worker(Scheduler& scheduler, std::atomic<int>& counter, int count) {
	co_await scheduler.schedule();
	std::vector<Task<void>> tasks;
	for (int i = 0; i < count; ++i)
		tasks.push_back(hop(scheduler, counter));
	co_await flight::when_all(std::move(tasks));
}

void test_full_queue_falls_back_inline() {
	Scheduler scheduler { Scheduler::Config { .worker_count = 2, .queue_capacity = 2 } };
	std::atomic<int> counter { 0 };
	flight::sync_wait(fan_out_from_worker(scheduler, counter, 10'000));
	check(counter.load() == 10'000, "a full queue on a worker runs the job inline instead of deadlocking");
}

void test_external_producer_waits_for_space() {
	std::atomic<int> counter { 0 };
	{
		Scheduler scheduler { Scheduler::Config { .worker_count = 1, .queue_capacity = 2 } };
		for (int i = 0; i < 10'000; ++i)
			scheduler.spawn(bump(counter));
	}
	check(counter.load() == 10'000, "a full queue makes an external producer wait instead of dropping jobs");
}

void test_shutdown() {
	{
		Scheduler idle { small_pool() };
		std::this_thread::sleep_for(std::chrono::milliseconds(20));
	}
	std::atomic<int> counter { 0 };
	{
		Scheduler busy { small_pool() };
		for (int i = 0; i < 1'000; ++i)
			busy.spawn(hop(busy, counter));
	}
	check(counter.load() == 1'000, "destroying a busy scheduler drains queued work");
}

// JobGraph ------------------------------------------------------------------------------------------------------

void test_graph_diamond() {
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
	check(order[0] < order[1] && order[0] < order[2], "A runs before B and C");
	check(order[1] < order[3] && order[2] < order[3], "D runs after B and C");
	check(clock.load() == 4, "every node runs exactly once");
}

void test_graph_results() {
	Scheduler scheduler { small_pool() };
	JobGraph graph;
	auto value = graph.add([] { return 21; });
	auto unique = graph.add([owned = std::make_unique<int>(5)] { return *owned * 2; });
	auto from_task = graph.add([&scheduler]() -> Task<std::string> {
		co_await scheduler.schedule();
		co_return "task";
	});
	auto failing = graph.add([]() -> int { throw std::logic_error("node failed"); });
	value.precede(failing);
	flight::sync_wait(graph.run(scheduler));
	check(value.result() == 21, "a node keeps its return value");
	check(unique.result() == 10, "a move-only lambda can be a node");
	check(from_task.result() == "task", "a node returning Task<R> is awaited");
	bool caught = false;
	try {
		failing.result();
	} catch (const std::logic_error&) {
		caught = true;
	}
	check(caught, "result() rethrows the node's exception");
}

void test_graph_wide() {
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
	check(sink.result() == 1'000, "the sink sees every predecessor's effects");
}

// Types ---------------------------------------------------------------------------------------------------------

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

Task<int> use_custom_awaiter(Scheduler& scheduler) {
	const int seven = co_await ViaPool { scheduler };
	co_return Scheduler::current() == &scheduler ? seven : 0;
}

void test_types() {
	Scheduler scheduler { small_pool() };
	check(flight::sync_wait(make_no_default()).value == 3, "Task<T> works without a default constructor");
	check(*flight::sync_wait(make_unique_int()) == 9, "Task<std::unique_ptr<int>> moves the result out");
	int target = 1;
	int& ref = flight::sync_wait(pick(target));
	ref = 2;
	check(target == 2, "Task<int&> returns the referenced object");
	check(flight::sync_wait(make_throwing_move()).value == 4, "Task<T> accepts a throwing move constructor");
	check(flight::sync_wait(use_custom_awaiter(scheduler)) == 7, "user awaiters can resume through enqueue_job");
	auto bound =
			flight::task_from([](std::unique_ptr<int> p, int add) { return *p + add; }, std::make_unique<int>(1), 2);
	check(flight::sync_wait(std::move(bound)) == 3, "task_from moves the callable and arguments into the frame");
}

} //namespace

int main() {
	test_result();
	test_exceptions();
	test_hops_to_worker();
	test_worker_count();
	test_many_spawns();
	test_when_all_vector();
	test_when_all_mixed();
	test_full_queue_falls_back_inline();
	test_external_producer_waits_for_space();
	test_shutdown();
	test_graph_diamond();
	test_graph_results();
	test_graph_wide();
	test_types();

	if (failures == 0)
		std::cout << "All scheduler tests passed\n";
	return failures == 0 ? 0 : 1;
}
