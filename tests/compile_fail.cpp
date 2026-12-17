// Each FLIGHT_CF_* case must fail to compile; with none defined the file must build (the control case).
#include <atomic>

import flight;

#if defined(FLIGHT_CF_RVALUE_REFERENCE)
flight::Task<int&&> bad() {
	co_return 1;
}
#elif defined(FLIGHT_CF_NON_MOVABLE)
flight::Task<std::atomic<int>> bad() {
	co_return 1;
}
#elif defined(FLIGHT_CF_SCHEDULE_NOT_CALLABLE)
void bad(flight::Scheduler& scheduler) {
	(void)scheduler.schedule(42);
}
#endif

int main() {
	return 0;
}
