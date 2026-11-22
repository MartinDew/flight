// Each FLIGHT_CF_* case must fail to compile; with none defined the file must build (the control case).
import std;
import flight;

#if defined(FLIGHT_CF_RVALUE_REFERENCE)
flight::Task<int&&> bad() {
	co_return 1;
}
#elif defined(FLIGHT_CF_NON_MOVABLE)
flight::Task<std::atomic<int>> bad() {
	co_return 1;
}
#elif defined(FLIGHT_CF_SPAWN_WITH_RESULT)
flight::Task<int> value() {
	co_return 1;
}

void bad(flight::Scheduler& scheduler) {
	scheduler.spawn(value());
}
#endif

int main() {
	return 0;
}
