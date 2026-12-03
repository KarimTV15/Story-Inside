// Minimal dependency-free test harness (keeps CI offline-friendly).
#pragma once

#include <functional>
#include <iostream>
#include <string>
#include <vector>

namespace bisr::test {

struct TestCase {
    const char* name;
    std::function<void()> fn;
};

std::vector<TestCase>& registry();
int& failure_count();

struct Registrar {
    Registrar(const char* name, std::function<void()> fn) { registry().push_back({name, std::move(fn)}); }
};

} // namespace bisr::test

#define BISR_CONCAT_INNER(a, b) a##b
#define BISR_CONCAT(a, b) BISR_CONCAT_INNER(a, b)

#define TEST_CASE(name)                                                                        \
    static void BISR_CONCAT(bisr_test_fn_, __LINE__)();                                        \
    static ::bisr::test::Registrar BISR_CONCAT(bisr_test_reg_, __LINE__)(name,                 \
                                                                         &BISR_CONCAT(bisr_test_fn_, __LINE__)); \
    static void BISR_CONCAT(bisr_test_fn_, __LINE__)()

#define CHECK(expr)                                                                            \
    do {                                                                                       \
        if (!(expr)) {                                                                         \
            ++::bisr::test::failure_count();                                                   \
            std::cerr << __FILE__ << ":" << __LINE__ << ": CHECK failed: " #expr "\n";        \
        }                                                                                      \
    } while (0)

#define CHECK_EQ(a, b)                                                                         \
    do {                                                                                       \
        const auto& bisr_a_ = (a);                                                             \
        const auto& bisr_b_ = (b);                                                             \
        if (!(bisr_a_ == bisr_b_)) {                                                           \
            ++::bisr::test::failure_count();                                                   \
            std::cerr << __FILE__ << ":" << __LINE__ << ": CHECK_EQ failed: " #a " == " #b     \
                      << " (" << +bisr_a_ << " vs " << +bisr_b_ << ")\n";                      \
        }                                                                                      \
    } while (0)

// Like CHECK, but leaves the test case on failure (for pointers the rest of the case uses).
#define REQUIRE(expr)                                                                          \
    do {                                                                                       \
        if (!(expr)) {                                                                         \
            ++::bisr::test::failure_count();                                                   \
            std::cerr << __FILE__ << ":" << __LINE__ << ": REQUIRE failed: " #expr "\n";      \
            return;                                                                            \
        }                                                                                      \
    } while (0)
