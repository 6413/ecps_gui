#pragma once

#include <algorithm>
#include <cstdint>
#include <unordered_map>

// Slows down guessing a channel's password. After a few wrong ones each more doubles the wait, up to a minute.
// Counted per address and channel, a new connection does not start over. No clock here: the caller gives the time in ns
struct password_guard_t {
  struct entry_t {
    std::uint32_t failed = 0;
    std::uint64_t last_failed_at = 0;
    std::uint64_t blocked_until = 0;
  };

  static std::uint64_t key(std::uint32_t ip, std::uint32_t channel) {
    return (std::uint64_t)ip << 32 | channel;
  }
  bool may_try(std::uint64_t key, std::uint64_t now) const {
    auto found = entries.find(key);
    return found == entries.end() || now >= found->second.blocked_until;
  }
  void failed(std::uint64_t key, std::uint64_t now) {
    if (entries.size() >= max_entries) {
      forget_old(now);
    }
    auto& e = entries[key];
    if (e.failed && now - e.last_failed_at >= forget_after) {
      e = {};
    }
    e.last_failed_at = now;
    if (++e.failed >= free_tries) {
      e.blocked_until = now + std::min(second << std::min(e.failed - free_tries, 6u), max_wait);
    }
  }
  void passed(std::uint64_t key) {
    entries.erase(key);
  }
  // when it is still full the ones closest to being allowed go, never the whole table
  void forget_old(std::uint64_t now) {
    std::erase_if(entries, [&](const auto& e) { return now - e.second.last_failed_at >= forget_after; });
    if (entries.size() >= max_entries) {
      std::erase_if(entries, [&](const auto& e) { return now >= e.second.blocked_until; });
    }
    while (entries.size() >= max_entries) {
      entries.erase(entries.begin());
    }
  }

  static constexpr std::uint64_t second = 1'000'000'000ull;
  static constexpr std::uint64_t max_wait = 60 * second;
  static constexpr std::uint64_t forget_after = 15 * 60 * second;
  static constexpr std::uint32_t free_tries = 5;
  static constexpr std::size_t max_entries = 16384;
  std::unordered_map<std::uint64_t, entry_t> entries;
};