// =====================================================================================
//  ZeloraTuner.NativeTests - minimal check / run helpers shared by the test files.
// =====================================================================================
#pragma once

#include <cmath>
#include <cstdio>
#include <functional>

namespace zelora::test {

inline int g_failures = 0;
inline int g_checks = 0;

inline void Check(bool condition, const char* expression, const char* file, int line) {
    ++g_checks;
    if (!condition) {
        ++g_failures;
        std::printf("    FAIL %s:%d  %s\n", file, line, expression);
    }
}

inline void Run(const char* name, const std::function<void()>& test) {
    const int before = g_failures;
    std::printf("[ RUN  ] %s\n", name);
    test();
    std::printf("[ %s ] %s\n", g_failures == before ? " OK " : "FAIL", name);
}

}  // namespace zelora::test

#define CHECK(x) ::zelora::test::Check((x), #x, __FILE__, __LINE__)
#define CHECK_NEAR(a, b, eps) \
    ::zelora::test::Check(std::fabs(static_cast<double>(a) - static_cast<double>(b)) <= (eps), #a " ~= " #b, __FILE__, __LINE__)

// Defined in OverlayTests.cpp.
void RunOverlayTests();
