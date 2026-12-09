#pragma once
#include <cstdio>
#include <cstdlib>

static int g_fail = 0, g_pass = 0;
#define CHECK(cond)                                                              \
    do {                                                                         \
        if (cond) ++g_pass;                                                      \
        else { ++g_fail; std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond); } \
    } while (0)
#define TEST_DONE(name)                                                          \
    do {                                                                         \
        std::printf("%s: %d passed, %d failed\n", name, g_pass, g_fail);         \
        return g_fail ? 1 : 0;                                                   \
    } while (0)
