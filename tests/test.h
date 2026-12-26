#pragma once

// TEST("what it is about") { check(ok, "what has to hold", a number to see); } in any .cpp of this folder, run.sh finds it.
// For the parts that need no window, sound or network and get the time from outside

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <random>
#include <string>
#include <unordered_map>
#include <vector>

struct test_t { const char* name; void (*run)(); };
std::vector<test_t>& tests();
void check(bool ok, const char* what, double value = 0);
extern std::string tests_folder;
extern bool write_protocol;

#define TEST_JOIN2(a, b) a##b
#define TEST_JOIN(a, b) TEST_JOIN2(a, b)
#define TEST(name) \
  static void TEST_JOIN(test_, __LINE__)(); \
  static int TEST_JOIN(added_, __LINE__) = (tests().push_back({name, TEST_JOIN(test_, __LINE__)}), 0); \
  static void TEST_JOIN(test_, __LINE__)()

inline constexpr std::uint64_t ms = 1'000'000; // in ns
