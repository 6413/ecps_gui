#pragma once

// milliseconds since this process started, for the "startup:" lines in the log: where the time to the first
// drawn frame goes (after an update the window is away for that long)
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#if defined(__linux__)
#include <unistd.h>
#endif
#if defined(_WIN32)
#include <windows.h>
#endif

inline std::int64_t startup_ms() {
#if defined(_WIN32)
  FILETIME created, exited, kernel, user, now;
  if (GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user)) {
    GetSystemTimeAsFileTime(&now);
    auto ticks = [](FILETIME t) { return (std::int64_t(t.dwHighDateTime) << 32) | t.dwLowDateTime; };
    return (ticks(now) - ticks(created)) / 10000;
  }
#elif defined(__linux__)
  // the process's start (field 22 of /proc/self/stat, clock ticks since boot) against the time since boot. Counted
  // from the first call instead, the first startup line always said 0 ms
  {
    std::FILE* stat = std::fopen("/proc/self/stat", "r");
    std::FILE* uptime = std::fopen("/proc/uptime", "r");
    char line[1024] = {};
    double up = 0;
    bool ok = stat && uptime && std::fgets(line, sizeof(line), stat) && std::fscanf(uptime, "%lf", &up) == 1;
    if (stat) { std::fclose(stat); }
    if (uptime) { std::fclose(uptime); }
    // the name in parentheses may hold spaces: the fields after it start at the last ')'
    const char* rest = ok ? std::strrchr(line, ')') : nullptr;
    unsigned long long start_ticks = 0;
    if (rest && std::sscanf(rest + 1, " %*c %*d %*d %*d %*d %*d %*u %*u %*u %*u %*u %*u %*u %*d %*d %*d %*d %*d %*d %llu", &start_ticks) == 1) {
      long hz = sysconf(_SC_CLK_TCK);
      if (hz > 0) {
        return (std::int64_t)((up - (double)start_ticks / (double)hz) * 1000.0);
      }
    }
  }
#endif
  static const auto first = std::chrono::steady_clock::now();
  return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - first).count();
}
