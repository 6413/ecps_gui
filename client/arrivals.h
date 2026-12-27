#pragma once

// Who comes into a channel and who leaves it, from one list of the server to the next. A new connection is called
// "User_a1b2c3" until its client asks for its own name a moment later, and an update has two connections of the same
// person for a moment (update_swap.h). Neither is anyone's business: a new one with such a name is held back until it has
// its name, at most hold_ns. Someone who leaves is heard when they are not back within left_ns (a lost connection), or
// within back_ns when a new one without a name is there, which may be them (an update). Their coming back in that time is
// silent too, and so are their stream's end and start in between.
// Used by ecps_s2c.cpp (the lists) and ecps_threads.cpp (the time), tests/arrivals.cpp

#include <algorithm>
#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

// session_t has session_id.i and username
template <typename session_t>
struct arrivals_t {
  static constexpr std::uint64_t hold_ns = 4'000'000'000ull;
  static constexpr std::uint64_t left_ns = 1'500'000'000ull;
  static constexpr std::uint64_t back_ns = 5'000'000'000ull;
  static constexpr std::uint64_t stream_back_ns = 10'000'000'000ull;
  // a stream that ends because its sharer left is told a little before or after the leaving
  static constexpr std::uint64_t stream_settle_ns = 400'000'000ull;

  // this program is being updated and its next version is already here: that one is held back until it takes over
  bool next_version_here = false;

  struct changes_t {
    std::vector<session_t> left, joined;
    bool joined_sound = false, stream_sound = false;
  };

  // "User_" and six hex digits, more when that one was taken
  static bool is_given_name(std::string_view name) {
    constexpr std::string_view start = "User_";
    return name.size() >= start.size() + 6 && name.starts_with(start) &&
      name.find_first_not_of("0123456789abcdef", start.size()) >= start.size() + 6;
  }

  // takes the held back ones out of now_in
  changes_t update(std::uint32_t channel, const std::vector<session_t>& before, std::vector<session_t>& now_in, std::uint32_t me, std::uint64_t now) {
    changes_t changes;
    std::erase_if(held, [&](const auto& h) { return h.second.channel == channel && !has(now_in, h.first); });
    std::erase_if(now_in, [&](const session_t& s) {
      std::uint32_t id = (std::uint32_t)s.session_id.i;
      if (id == me || has(before, id) || !is_given_name(s.username)) {
        return false;
      }
      auto it = held.try_emplace(id, held_t{channel, s, now}).first;
      return next_version_here || now - it->second.since < hold_ns;
    });
    for (const auto& s : before) {
      std::uint32_t id = (std::uint32_t)s.session_id.i;
      if (id == me || has(now_in, id)) {
        continue;
      }
      changes.left.push_back(s);
      gone[s.username] = {channel, now};
    }
    for (const auto& s : now_in) {
      std::uint32_t id = (std::uint32_t)s.session_id.i;
      if (id == me || has(before, id)) {
        continue;
      }
      if (auto h = held.find(id); h != held.end()) {
        // its stream began before it had its name: heard now, unless it goes on with the one before
        changes.stream_sound |= h->second.streams && stream_started(id, s.username);
        held.erase(id);
      }
      changes.joined.push_back(s);
      auto it = gone.find(s.username);
      changes.joined_sound |= it == gone.end() || now - it->second.at >= back_ns;
      if (it != gone.end()) {
        gone.erase(it);
      }
    }
    return changes;
  }

  void stream_stopped(std::uint32_t session, const std::string& name, std::uint64_t now) {
    streams[name] = {session, now};
  }
  // true when it is heard
  bool stream_started(std::uint32_t session, const std::string& name) {
    if (auto h = held.find(session); h != held.end() && name.empty()) {
      h->second.streams = true;
      return false;
    }
    return streams.erase(name) == 0;
  }

  struct due_t {
    bool leave = false, stream_stop = false, stream_start = false;
  };
  // looked at all the time, there is hardly ever anything in it. show(channel, session): one that keeps the name it was
  // given comes into the list after all. there(name) and connected(session): in one of our channels now
  template <typename show_f, typename there_f, typename connected_f>
  due_t tick(std::uint64_t now, show_f&& show, there_f&& there, connected_f&& connected) {
    due_t due;
    if (held.empty() && gone.empty() && streams.empty()) {
      return due;
    }
    std::erase_if(held, [&](const auto& h) {
      if (next_version_here || now - h.second.since < hold_ns) {
        return false;
      }
      show(h.second.channel, h.second.session);
      due.stream_start |= h.second.streams;
      return true;
    });
    std::erase_if(gone, [&](const auto& g) {
      bool may_be_back = std::any_of(held.begin(), held.end(), [&](const auto& h) { return h.second.channel == g.second.channel; });
      bool over = now - g.second.at >= (may_be_back ? back_ns : left_ns);
      due.leave |= over && !there(g.first);
      return over;
    });
    std::erase_if(streams, [&](const auto& s) {
      std::uint64_t since = now - s.second.at;
      // stopped by someone who stays, or by someone who came back without it. Of one who left the leaving is heard
      if (since >= stream_settle_ns && connected(s.second.session)) {
        due.stream_stop = true;
        return true;
      }
      if (since >= stream_back_ns) {
        due.stream_stop |= there(s.first);
        return true;
      }
      return false;
    });
    return due;
  }

  void clear() {
    held.clear();
    gone.clear();
    streams.clear();
  }

private:
  struct held_t {
    std::uint32_t channel;
    session_t session;
    std::uint64_t since;
    bool streams = false;
  };
  static bool has(const std::vector<session_t>& list, std::uint32_t id) {
    return std::any_of(list.begin(), list.end(), [id](const session_t& s) { return (std::uint32_t)s.session_id.i == id; });
  }
  struct gone_t {
    std::uint32_t channel;
    std::uint64_t at;
  };
  struct stream_t {
    std::uint32_t session;
    std::uint64_t at;
  };

  std::unordered_map<std::uint32_t, held_t> held;
  // by name, the connection is another one after an update
  std::unordered_map<std::string, gone_t> gone;
  std::unordered_map<std::string, stream_t> streams;
};
