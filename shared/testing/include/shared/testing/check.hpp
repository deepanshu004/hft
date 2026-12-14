#pragma once
#include <cstdio>

// A minimal, zero-dependency test harness. Each test is a small executable that uses
// CHECK(...) and ends with RETURN_TEST_RESULT(); CTest treats a non-zero exit as failure.
// Deliberately tiny to keep the build offline and one-command; can be swapped for
// doctest/Catch2 later without changing the test bodies much.
namespace brindco::testing {

inline int& failure_count() {
  static int n = 0;
  return n;
}

}  // namespace brindco::testing

#define CHECK(cond)                                                                   \
  do {                                                                                \
    if (!(cond)) {                                                                    \
      ++::brindco::testing::failure_count();                                          \
      std::fprintf(stderr, "CHECK failed: %s  [%s:%d]\n", #cond, __FILE__, __LINE__); \
    }                                                                                 \
  } while (0)

#define CHECK_MSG(cond, msg)                                                                  \
  do {                                                                                        \
    if (!(cond)) {                                                                            \
      ++::brindco::testing::failure_count();                                                  \
      std::fprintf(stderr, "CHECK failed: %s (%s)  [%s:%d]\n", #cond, msg, __FILE__, __LINE__); \
    }                                                                                         \
  } while (0)

#define RETURN_TEST_RESULT() return ::brindco::testing::failure_count() == 0 ? 0 : 1
