#pragma once
#include <cstdio>
#include <iostream>

inline int g_failed = 0, g_checked = 0;

#define CHECK(condition)                                                     \
    do {                                                                     \
        ++g_checked;                                                         \
        if (!(condition)) {                                                  \
            ++g_failed;                                                      \
            std::printf("%s:%d: failed: %s\n", __FILE__, __LINE__, #condition); \
        }                                                                    \
    } while (0)

#define CHECK_EQUAL(a, b)                                                    \
    do {                                                                     \
        ++g_checked;                                                         \
        const auto left = (a);                                                \
        const auto right = (b);                                              \
        if (!(left == right)) {                                              \
            ++g_failed;                                                      \
            std::cout << __FILE__ << ":" << __LINE__ << ": " << #a << " is \"" << left << "\", expected \"" << right << "\"\n"; \
        }                                                                    \
    } while (0)

inline int Finish()
{
    std::printf("%d checks, %d failed\n", g_checked, g_failed);
    return g_failed != 0;
}
