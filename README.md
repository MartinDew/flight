# flight

A small C++23 coroutine job system, built as a C++ module (`import flight;`). It provides:

- **`Scheduler`**: a worker thread pool fed by a lock-free MPMC queue ([atomic_queue](https://github.com/max0x7ba/atomic_queue)).
- **`Task<T>`**: a lazy, move-only coroutine type. Nothing runs until it is awaited or scheduled.
- **`Job<T>`**: work that is already running. `scheduler.schedule(task)` or `scheduler.schedule(callable, args...)` starts it immediately; `co_await` the job from a coroutine, or poll it from plain code.
- **`when_all`, `Scheduler::when_all`**: run tasks in parallel and gather their results.
- **`JobGraph`**: a dependency graph of callables, each run on the scheduler once its predecessors finish.

## Requirements

- CMake 3.28 or newer (4.4 or newer for clang-cl)
- Ninja (C++ modules need the Ninja generator)
- A C++23 compiler with C++20 module support (`<print>` is used internally). CI covers GCC 16, Clang 23, MSVC, clang-cl and Apple/Homebrew Clang.
- Python 3 (only for the helper scripts in `tools/`)

Dependencies (atomic_queue, and GoogleTest for tests) are fetched by CMake automatically.

## Build

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build --output-on-failure
```

Binaries land in `build/bin/`. Run the example with `build/bin/flight_scheduler_example`.

### clang-cl

Specifically for clang-cl, use CMake 4.4 or newer and set both compilers:

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER=clang-cl -DCMAKE_CXX_COMPILER=clang-cl
```

### CMake options

| Option                       | Default | Meaning                                                     |
|------------------------------|---------|-------------------------------------------------------------|
| `BUILD_SHARED_LIBS`          | `OFF`   | Build `flight` as a shared library                          |
| `BUILD_TESTING`              | `ON`    | Build the tests (fetches GoogleTest)                        |
| `FLIGHT_BUILD_EXAMPLES`      | `ON`    | Build the example and benchmark                             |
| `FLIGHT_ENABLE_SANITIZERS`   | `OFF`   | Debug builds with ASan + UBSan (non-MSVC)                   |
| `FLIGHT_ENABLE_TSAN`         | `OFF`   | ThreadSanitizer (non-MSVC); exclusive with the option above |

## Using flight in your project

Add the repository as a subdirectory (or fetch it with `FetchContent`) and link the `flight` target:

```cmake
add_subdirectory(flight)
target_link_libraries(my_app PRIVATE flight)
```

Your project must also use the Ninja generator with C++23. `import std;` is optional: flight uses ordinary standard headers internally.

## Usage

A `Task<T>` is a recipe: a coroutine that does nothing until something starts it. `scheduler.schedule(...)` starts it on a worker right away and returns a `Job<T>`, the handle to the running work. How you collect a job depends on where you are:

- **Plain code** (`main`, a frame loop) can't `co_await`. Poll `job.done()` and read `job.result()`, or block with `job.wait()`.
- **Inside a task**, `co_await std::move(job)`.
- **Not at all**: fire and forget with `scheduler.fire_and_forget(...)`.

```cpp
#include <print>

import flight;

flight::Task<int> load_asset(int id) {
	co_return id * 10;
}

flight::Task<int> load_level(flight::Scheduler& scheduler) {
	// Starts the three loads on workers at once; results keep argument order.
	auto [a, b, c] = co_await scheduler.when_all(load_asset(1), load_asset(2), load_asset(3));
	co_return a + b + c;
}

int main() {
	flight::Scheduler scheduler;

	// Start now and block until done.
	std::println("level size: {}", scheduler.schedule(load_level(scheduler)).wait());

	// Start now, collect later: plain callables work too, and the loop keeps going while the job runs.
	flight::Job<int> checksum = scheduler.schedule([](int seed) { return seed * 31 + 7; }, 42);
	int polls = 0;
	while (!checksum.done())
		++polls;
	std::println("checksum {} after {} polls", checksum.result(), polls);

	// Fire and forget: no handle is kept; an exception the work throws calls std::terminate.
	scheduler.fire_and_forget([] { std::println("background work"); });

	// A dependency graph: render runs after physics and animation.
	flight::JobGraph frame;
	auto physics   = frame.add([] { std::println("physics"); });
	auto animation = frame.add([] { std::println("animation"); });
	auto render    = frame.add([] { std::println("render"); });
	physics.precede(render);
	animation.precede(render);
	frame.run(scheduler).wait();
}
```

### Scheduler

```cpp
flight::Scheduler scheduler;                       // defaults
flight::Scheduler scheduler({ .worker_count = 8, .queue_capacity = 8192 });
```

| `Config` field     | Default | Meaning                                                               |
|--------------------|---------|-----------------------------------------------------------------------|
| `worker_count`     | `0`     | `0` = `hardware_concurrency() - reserved_threads`, at least one worker |
| `reserved_threads` | `1`     | Hardware threads left free when `worker_count` is `0`                 |
| `queue_capacity`   | `4096`  | Per priority. Rounded up to a power of two, minimum 64                |

`scheduler.reserve_thread()` retires one worker (after its current job; never the last one) and `scheduler.drop_thread()` adds one back. Both return `false` when they can't act.

Tasks never refer to a scheduler; the code that starts a task decides where it runs. A task that is `co_await`ed without being scheduled runs on the awaiting thread. Task code therefore only runs on workers: plain code can't `co_await`, so it always goes through `schedule()`.

- `scheduler.schedule(task)` queues `task` on a worker right away and returns a `Job<T>`. If a worker finds the queue full, the task runs inline there before `schedule` returns.
- `scheduler.schedule(f, args...)` does the same for a plain function, lambda or other callable; it is `schedule(task_from(f, args...))`. A callable that returns a `Task` is awaited, so the result is `Job<T>`, not `Job<Task<T>>`.
- `scheduler.when_all(...)` queues several tasks on workers right away and returns one `Job` for all of them; see [Combining](#combining).
- `scheduler.fire_and_forget(...)` starts work without keeping a handle. It takes the same arguments as `schedule` and is provided for ease of use: it behaves like `scheduler.schedule(...).release()`, using a lighter frame with no `Job` bookkeeping. A result is discarded, and an exception the work throws calls `std::terminate`, since nothing can read it.
- Every starting function also takes a leading `flight::Priority` (`High`, `Normal`, `Low`; `Normal` when omitted): `scheduler.schedule(Priority::High, task)`, `scheduler.when_all(Priority::Low, ...)`, `scheduler.fire_and_forget(Priority::Low, f)`, `graph.run(scheduler, Priority::High)`. Each priority has its own queue, and a worker takes from `High` before `Normal` before `Low`; order within a priority is first in, first out. The priority only decides when work first starts: it isn't preempted, and a coroutine resumed after `co_await` continues where the awaited work finished. Ordering is strict: while higher-priority work keeps arriving, `Low` (and `Normal` under `High`) work may not run at all. Use `Low` only for work that can wait indefinitely, and don't `co_await` a `Low` job from higher-priority work.
- After `co_await` on a job, a coroutine continues on the worker that finished it (or inline, if it was already done), not on the thread that started it.
- `Scheduler::current()` returns the owning scheduler on a worker thread, or `nullptr` elsewhere.

### Tasks

- `Task<T>` is lazy and owns its coroutine frame. `T` may be `void`, an lvalue reference, or a movable type. `Task<T&&>` is rejected at compile time.
- `flight::task_from(f, args...)` wraps a callable into a `Task`, moving the arguments into the frame so nothing dangles the way lambda captures can. Pass `std::ref(x)` to share an object instead; it must then outlive the task.
- Exceptions thrown in a task are rethrown when it is awaited.

### Jobs

`schedule`, `Scheduler::when_all` and `JobGraph::run` return a `Job<T>`: the work is already running, and the job is how you collect it.

- `co_await std::move(job)` from a coroutine.
- From plain code (a frame loop, for example), check `job.done()` and then read `job.result()`. It returns the value or rethrows.
- `job.wait()` blocks the calling thread until the job is done, then returns the value or rethrows. It's the plain-code counterpart of `co_await`. **Never call it from a worker thread** (inside a task); it asserts if you do, because it would hold the worker hostage. Use `co_await` there.
- A job's result is read once: by one `co_await`, one `result()` or one `wait()`. Reading it twice asserts.
- Jobs are move-only and `[[nodiscard]]`, so an ignored `schedule(...)` result is a compiler warning. Dropping a job, or giving up its handle with `job.release()`, doesn't stop the work. If that work throws and nobody reads the result, the program calls `std::terminate`.

```cpp
flight::Job<Texture> texture = scheduler.schedule(load_texture("hero.png"));
while (running) {
	if (texture.valid() && texture.done()) {
		use(texture.result());
		texture = {};
	}
	render_frame();
}
```

### Combining

- `scheduler.when_all(task1, task2, ...)` queues every task on a worker right away and returns a `Job` that completes when all have finished. It returns a tuple of results in order (`void` becomes `std::monostate`); passing a `std::vector<Task<T>>` returns a vector instead. The awaiting coroutine resumes on whichever thread finishes last.
- `flight::when_all(...)` returns the same results, but is a lazy `Task` that awaits each argument on the awaiting thread, so plain tasks run one after another. It also accepts jobs (or a `std::vector<Job<T>>`), which are already running in parallel: `flight::when_all(scheduler.schedule(a), scheduler.schedule(b))` behaves like `scheduler.when_all(a, b)`. Being a `Task`, it is `co_await`ed inside a task; plain code schedules it first: `scheduler.schedule(flight::when_all(...)).wait()`.
- If a task throws, awaiting either `when_all` rethrows the exception once every task has finished.

### JobGraph

- `graph.add(callable)` adds a node. The callable may return a value, `void`, or a `Task`. It returns a `JobNode`.
- `a.precede(b)` makes `b` wait for `a`. Both nodes must be in the same graph and the graph must not have started. Cycles are caught by an assertion.
- `graph.run(scheduler)` starts the root nodes right away and returns a `Job<void>` that completes once every node has run. `co_await` it or `wait()` on it. A graph runs only once and must outlive its job.
- `node.result()` reads a node's value after the run and rethrows anything the node threw.

Contract violations (for example `job.wait()` on a worker, or a dependency cycle) print a message with the source location and call `std::terminate`.

## Examples and benchmark

- `examples/scheduler.cpp` is the program above (`flight_scheduler_example`).
- `examples/async_and_wait.cpp` keeps the main thread busy while a scheduled job runs, then waits for it (`async_and_wait`).
- `examples/bench_scheduler.cpp` measures raw atomic_queue variants against the scheduler (`flight_bench_scheduler`). Build it in Release.

## Tests

Tests use GoogleTest. They also include compile-fail checks (`flight.compile_fail.*`) that pass only when invalid usage, such as `Task<T&&>`, non-movable results or `schedule()` of something that is neither a task nor callable, fails to compile.

```sh
ctest --test-dir build --output-on-failure
```

`tools/tests/run_tests.py` configures, builds and tests one or more configurations (`debug`, `release`, `asan`, `tsan`, `clang`) and writes logs and a summary to `tools/tests/results/`:

```sh
python tools/tests/run_tests.py --configs debug,asan
python tools/tests/run_tests.py --configs all -R scheduler -j 4
```

## Contributing

Enable the formatting pre-commit hook, which runs `clang-format` on staged C++ files:

```sh
git config core.hooksPath .githooks
```

Format the whole project with `tools/format/format_project.py` and check it with `tools/format/validate_format.py`.

## License

MIT. See [LICENSE](LICENSE).
