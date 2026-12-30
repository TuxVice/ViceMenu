/**
 *
 * the offline tests' checks: a line each, and a count of those that failed
 */
#pragma once
#include <cstdio>

namespace test {

inline int g_fail = 0;

/**
 *
 * say how a check went
 *
 * @param ok whether it held
 * @param what what was checked
 */
inline void check(bool ok, const char* what) {
    printf("%s %s\n", ok ? "pass" : "FAIL", what);
    if (!ok) g_fail++;
}

/**
 *
 * the last line and the exit code
 *
 * @returns {int} 0 when every check held
 */
inline int done() {
    printf(g_fail ? "FAIL: %d\n" : "PASS\n", g_fail);
    return g_fail ? 1 : 0;
}

}  // namespace test
