#include "test_framework.h"

namespace bisr::test {
std::vector<TestCase>& registry() {
    static std::vector<TestCase> r;
    return r;
}
int& failure_count() {
    static int n = 0;
    return n;
}
} // namespace bisr::test

int main() {
    using namespace bisr::test;
    int failed_tests = 0;
    for (const auto& tc : registry()) {
        const int before = failure_count();
        tc.fn();
        const bool ok = failure_count() == before;
        failed_tests += ok ? 0 : 1;
        std::cout << (ok ? "[PASS] " : "[FAIL] ") << tc.name << "\n";
    }
    std::cout << registry().size() - static_cast<std::size_t>(failed_tests) << "/" << registry().size()
              << " tests passed\n";
    return failed_tests == 0 ? 0 : 1;
}
