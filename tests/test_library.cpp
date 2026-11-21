#include "flight/library.h"

import std;

namespace {

int failures = 0;

void check(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "FAIL: " << message << '\n';
        ++failures;
    }
}

} // namespace

int main() {
    // Capture what hello() writes to stdout.
    std::ostringstream captured;
    std::streambuf* original = std::cout.rdbuf(captured.rdbuf());
    hello();
    std::cout.rdbuf(original);

    check(captured.str() == "Hello, World!\n", "hello() prints \"Hello, World!\" followed by a newline");

    if (failures == 0) {
        std::cout << "All tests passed\n";
    }
    return failures == 0 ? 0 : 1;
}
