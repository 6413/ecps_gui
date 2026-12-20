#pragma once

// milliseconds since this process started, for the "startup:" lines in the log: where the time to the first
// drawn frame goes (after an update the window is away for that long)
#include <chrono>
#include <cstdint>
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
#endif
  static const auto first = std::chrono::steady_clock::now();
  return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - first).count();
}
