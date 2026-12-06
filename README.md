# flight

A small C++23 coroutine job system, built as a C++ module (`import flight;`). It provides:

- **`Scheduler`**: a worker thread pool fed by a lock-free MPMC queue ([atomic_queue](https://github.com/max0x7ba/atomic_queue)).
- **`Task<T>`**: a lazy, move-only coroutine type. Nothing runs until it is awaited.
- **`Job<T>`**: a task that is already running. `scheduler.schedule(task)` starts it immediately; `co_await` it from a coroutine, or poll it from plain code.
- **`wait_for_task`, `when_all`, `Scheduler::when_all`**: block on a task or job from a non-worker thread, or run tasks in parallel and gather results.
- **`JobGraph`**: a dependency graph of callables, each run on the scheduler once its predecessors finish.

## Requirements

- CMake 4.4 or newer
- Ninja (modules and `import std;` need the Ninja generator)
- A C++23 compiler with `import std;` support. CI covers GCC 16, Clang 23 (libc++), MSVC, clang-cl and Apple/Homebrew Clang.
- Python 3 (only for the helper scripts in `tools/`)

Dependencies (atomic_queue, and GoogleTest for tests) are fetched by CMake automatically.

## Build

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build --output-on-failure
```

Binaries land in `build/bin/`. Run the example with `build/bin/flight_scheduler_example`.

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

Your project must also use the Ninja generator and enable `import std;` (`CMAKE_CXX_MODULE_STD`) with C++23.

## Usage

```cpp
import std;
import flight;

flight::Task<int> load_asset(int id) {
	co_return id * 10;
}

flight::Task<int> load_level(flight::Scheduler& scheduler) {
	// Queues the three loads on workers so they run in parallel; results keep argument order.
	auto [a, b, c] = co_await scheduler.when_all(load_asset(1), load_asset(2), load_asset(3));
	co_return a + b + c;
}

int main() {
	flight::Scheduler scheduler;
	std::println("level size: {}", flight::wait_for_task(scheduler.schedule(load_level(scheduler))));

	// A dependency graph: render runs after physics and animation.
	flight::JobGraph frame;
	auto physics   = frame.add([] { std::println("physics"); });
	auto animation = frame.add([] { std::println("animation"); });
	auto render    = frame.add([] { std::println("render"); });
	physics.precede(render);
	animation.precede(render);
	flight::wait_for_task(frame.run(scheduler));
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
| `queue_capacity`   | `4096`  | Rounded up to a power of two, minimum 64                              |

`scheduler.reserve_thread()` retires one worker (after its current job; never the last one) and `scheduler.drop_thread()` adds one back. Both return `false` when they can't act.

Tasks never refer to a scheduler; the code that starts a task decides where it runs. A task that is awaited or `wait_for_task`ed without a scheduler runs on the calling thread.

- `scheduler.schedule(task)` queues `task` on a worker right away and returns a `Job<T>`. `co_await` the job for its result (or exception); the awaiting coroutine continues on the worker that finished it, or inline if it was already done. If a worker finds the queue full, the task runs inline there before `schedule` returns.
- `scheduler.when_all(...)` queues several tasks on workers right away and returns one `Job` for all of them; see [Waiting and combining](#waiting-and-combining).
- `scheduler.schedule(f, args...)` does the same for a plain callable: it's `schedule(task_from(f, args...))`. A callable that returns a `Task` is awaited, so the result is `Job<T>`, not `Job<Task<T>>`.
- For fire-and-forget, drop the job: `(void)scheduler.schedule(task)`. The work still runs; an exception nobody reads calls `std::terminate`.
- `Scheduler::current()` returns the owning scheduler on a worker thread, or `nullptr` elsewhere.

### Tasks

- `Task<T>` is lazy and owns its coroutine frame. `T` may be `void`, an lvalue reference, or a movable type. `Task<T&&>` is rejected at compile time.
- `flight::task_from(f, args...)` wraps a callable into a `Task`, moving the arguments into the frame so nothing dangles the way lambda captures can. Pass `std::ref(x)` to share an object instead; it must then outlive the task.
- Exceptions thrown in a task are rethrown when it is awaited.

### Jobs

`schedule`, `Scheduler::when_all` and `JobGraph::run` return a `Job<T>`: the work is already running, and the job is how you collect it.

- `co_await std::move(job)` from a coroutine. A job can be awaited once.
- From plain code (a frame loop, for example), check `job.done()` and then read `job.result()` once. It returns the value or rethrows.
- `wait_for_task(std::move(job))` blocks a non-worker thread until the job is done.
- Dropping a job doesn't stop the work. If that work throws and nobody reads the result, the program calls `std::terminate`.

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

### Waiting and combining

- `wait_for_task(task)` (or `wait_for_task(job)`) blocks the calling thread until the work finishes and returns its result. **Never call it from a worker thread**; it asserts if you do. Use `co_await` there.
- `scheduler.when_all(task1, task2, ...)` queues every task on a worker right away and returns a `Job` that completes when all have finished. It returns a tuple of results in order (`void` becomes `std::monostate`); passing a `std::vector<Task<T>>` returns a vector instead. The awaiting coroutine resumes on whichever thread finishes last.
- `flight::when_all(...)` returns the same results, but is a lazy `Task` that awaits each argument on the awaiting thread, so plain tasks run one after another. It also accepts jobs (or a `std::vector<Job<T>>`), which are already running in parallel: `flight::when_all(scheduler.schedule(a), scheduler.schedule(b))` behaves like `scheduler.when_all(a, b)`.
- If a task throws, awaiting either `when_all` rethrows the exception once every task has finished.

### JobGraph

- `graph.add(callable)` adds a node. The callable may return a value, `void`, or a `Task`. It returns a `JobNode`.
- `a.precede(b)` makes `b` wait for `a`. Both nodes must be in the same graph and the graph must not have started. Cycles are caught by an assertion.
- `graph.run(scheduler)` starts the root nodes right away and returns a `Job<void>` that completes once every node has run. `co_await` it or `wait_for_task` it. A graph runs only once and must outlive its job.
- `node.result()` reads a node's value after the run and rethrows anything the node threw.

Contract violations (for example `wait_for_task` on a worker, or a dependency cycle) print a message with the source location and call `std::terminate`.

## Examples and benchmark

- `examples/scheduler.cpp` is the program above (`flight_scheduler_example`).
- `examples/bench_scheduler.cpp` measures raw atomic_queue variants against the scheduler (`flight_bench_scheduler`). Build it in Release.

## Tests

Tests use GoogleTest. They also include compile-fail checks (`flight.compile_fail.*`) that pass only when invalid usage, such as `Task<T&&>` or non-movable results, fails to compile.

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
