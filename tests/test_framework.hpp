#pragma once

#include <exception>
#include <functional>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace test_fw {

struct TestCase {
    std::string name;
    std::function<void()> fn;
};

inline std::vector<TestCase>& registry() {
    static std::vector<TestCase> tests;
    return tests;
}

struct Registrar {
    Registrar(const char* name, std::function<void()> fn) {
        registry().push_back(TestCase{name, std::move(fn)});
    }
};

inline int run_all() {
    int passed = 0;
    int failed = 0;

    for (const auto& tc : registry()) {
        try {
            tc.fn();
            std::cout << "[  PASS  ] " << tc.name << std::endl;
            ++passed;
        } catch (const std::exception& ex) {
            std::cout << "[  FAIL  ] " << tc.name << " -> " << ex.what() << "\n";
            ++failed;
        } catch (...) {
            std::cout << "[  FAIL  ] " << tc.name << " -> unknown exception\n";
            ++failed;
        }
    }

    std::cout << "\nSummary: " << passed << " passed, " << failed << " failed.\n";
    return failed == 0 ? 0 : 1;
}

}  // namespace test_fw

#define TEST_CASE(name)                                                           \
    static void test_fn_##name();                                                 \
    static ::test_fw::Registrar test_reg_##name(#name, &test_fn_##name);          \
    static void test_fn_##name()

#define ASSERT_TRUE(cond)                                                         \
    do {                                                                          \
        if (!(cond)) {                                                            \
            std::ostringstream oss;                                               \
            oss << __FILE__ << ":" << __LINE__ << " ASSERT_TRUE failed: " #cond;  \
            throw std::runtime_error(oss.str());                                  \
        }                                                                         \
    } while (false)

#define ASSERT_FALSE(cond) ASSERT_TRUE(!(cond))

#define ASSERT_EQ(a, b)                                                           \
    do {                                                                          \
        if (!((a) == (b))) {                                                      \
            std::ostringstream oss;                                               \
            oss << __FILE__ << ":" << __LINE__ << " ASSERT_EQ failed: "           \
                << #a << " != " << #b;                                            \
            throw std::runtime_error(oss.str());                                  \
        }                                                                         \
    } while (false)
