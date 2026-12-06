#pragma once

#include <functional>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace test_harness {

struct TestCase {
    std::string name;
    std::function<void()> fn;
};

inline std::vector<TestCase>& Registry() {
    static std::vector<TestCase> tests;
    return tests;
}

struct Registrar {
    Registrar(const char* name, std::function<void()> fn) {
        Registry().push_back({name, std::move(fn)});
    }
};

class AssertionFailure : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

}  // namespace test_harness

#define TEST_CASE(name)                                                         \
    static void test_fn_##name();                                               \
    static ::test_harness::Registrar reg_##name(#name, test_fn_##name);         \
    static void test_fn_##name()

#define EXPECT_TRUE(cond)                                                       \
    do {                                                                        \
        if (!(cond)) {                                                          \
            std::ostringstream _oss;                                            \
            _oss << __FILE__ << ":" << __LINE__ << " EXPECT_TRUE(" #cond ") failed"; \
            throw ::test_harness::AssertionFailure(_oss.str());                 \
        }                                                                       \
    } while (false)

#define EXPECT_FALSE(cond) EXPECT_TRUE(!(cond))

#define EXPECT_EQ(a, b)                                                         \
    do {                                                                        \
        const auto& _va = (a);                                                  \
        const auto& _vb = (b);                                                  \
        if (!(_va == _vb)) {                                                    \
            std::ostringstream _oss;                                            \
            _oss << __FILE__ << ":" << __LINE__ << " EXPECT_EQ(" #a ", " #b ") failed"; \
            throw ::test_harness::AssertionFailure(_oss.str());                 \
        }                                                                       \
    } while (false)

#define EXPECT_LE(a, b)                                                         \
    do {                                                                        \
        const auto& _va = (a);                                                  \
        const auto& _vb = (b);                                                  \
        if (!(_va <= _vb)) {                                                    \
            std::ostringstream _oss;                                            \
            _oss << __FILE__ << ":" << __LINE__ << " EXPECT_LE(" #a ", " #b ") failed"; \
            throw ::test_harness::AssertionFailure(_oss.str());                 \
        }                                                                       \
    } while (false)

#define EXPECT_GE(a, b)                                                         \
    do {                                                                        \
        const auto& _va = (a);                                                  \
        const auto& _vb = (b);                                                  \
        if (!(_va >= _vb)) {                                                    \
            std::ostringstream _oss;                                            \
            _oss << __FILE__ << ":" << __LINE__ << " EXPECT_GE(" #a ", " #b ") failed"; \
            throw ::test_harness::AssertionFailure(_oss.str());                 \
        }                                                                       \
    } while (false)
