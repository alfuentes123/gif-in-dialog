#include "test_runner.h"

#include <exception>
#include <iostream>

int main() {
    int passed = 0;
    int failed = 0;
    const auto& tests = test_harness::Registry();
    for (const auto& t : tests) {
        try {
            t.fn();
            ++passed;
            std::cout << "[PASS] " << t.name << "\n";
        } catch (const std::exception& ex) {
            ++failed;
            std::cerr << "[FAIL] " << t.name << ": " << ex.what() << "\n";
        } catch (...) {
            ++failed;
            std::cerr << "[FAIL] " << t.name << ": unknown exception\n";
        }
    }
    std::cout << "\nSummary: " << passed << " passed, " << failed << " failed (total "
              << tests.size() << ")\n";
    return failed == 0 ? 0 : 1;
}
