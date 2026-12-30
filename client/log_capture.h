#pragma once

// Keeps a copy of everything the program writes to stdout and stderr, so another client can read it.
// Both streams are redirected into pipes at the file descriptor level (fan::print, printf, std::cout and
// std::cerr all end up there) and each reader thread writes the bytes back to where they were going, so a
// terminal still shows everything. A windowed Windows build has no console, then there is nowhere to
// write back to: then everything also goes to ecps_log.txt next to the exe (the run before is ecps_log.prev.txt).

#include <algorithm>
#include <chrono>
#include <ctime>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#if defined(_WIN32)
  #ifndef WIN32_LEAN_AND_MEAN
    #define WIN32_LEAN_AND_MEAN
  #endif
  #ifndef NOMINMAX
    #define NOMINMAX
  #endif
  #include <windows.h>
  #include <io.h>
  #include <fcntl.h>
#else
  #include <fcntl.h>
  #include <unistd.h>
#endif

struct log_capture_t {
  struct chunk_t {
    std::uint64_t seq;
    std::uint8_t stream; // 1 stdout, 2 stderr
    std::string data;
  };

  // effectively the whole run, a reader that joins late gets all of it
  static constexpr std::size_t max_bytes = std::size_t(256) << 20;

  void start();

  // gives stdout and stderr back to where they went, before exec'ing another program that would
  // otherwise inherit pipes nobody reads
  void restore();

  // where stdout (1) or stderr (2) went before, -1 when there was nothing
  int original(int fd) const { return originals[fd - 1]; }

  // chunks after cursor, up to about limit bytes, oldest first
  std::vector<chunk_t> read_since(std::uint64_t cursor, std::size_t limit);

  // a cursor that makes read_since return roughly the last `bytes` of history
  std::uint64_t backlog_cursor(std::size_t bytes);

private:
  void push(std::uint8_t stream, const char* data, std::size_t size);

  void hook(int fd);

  static constexpr const char* log_path = "ecps_log.txt";
  static constexpr const char* log_prev_path = "ecps_log.prev.txt";
  std::FILE* file = nullptr;
  bool at_line_start = true;
  std::mutex mutex;
  std::deque<chunk_t> chunks;
  int originals[2] = {-1, -1};
  std::size_t stored = 0;
  std::uint64_t counter = 0;
  bool started = false;
};

log_capture_t& log_capture();
