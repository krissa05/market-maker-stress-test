// Minimal test harness. Unlike assert(), it still works in optimised builds.
#pragma once
#include <cstdio>

inline int g_failures = 0;
#define CHECK(x) \
    do { if (!(x)) { std::printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #x); ++g_failures; } } while (0)

inline void run(const char* name, void (*test)()) {
    const int before = g_failures;
    test();
    std::printf("%s %s\n", g_failures == before ? "ok  " : "FAIL", name);
}
