#include "test.h"
#include "../client/arrivals.h"

namespace {
  struct id_t { std::uint16_t i; };
  struct person_t { id_t session_id; std::string username; };
  using people_t = std::vector<person_t>;
  constexpr std::uint64_t msec = 1'000'000;
  const person_t me {{1}, "me"}, old {{2}, "jonz"}, fresh {{3}, "User_a1b2c3"}, named {{3}, "jonz"};

  // a channel as one client sees and hears it
  struct channel_t {
    arrivals_t<person_t> a;
    people_t shown {me, old};
    int joins = 0, leaves = 0, stops = 0, starts = 0;
    std::uint64_t at = 0;
    void list(people_t now_in) {
      auto c = a.update(2, shown, now_in, 1, at);
      joins += c.joined_sound;
      starts += c.stream_sound;
      shown = now_in;
    }
    void until(std::uint64_t end) {
      for (; at < end; at += 10 * msec) {
        auto due = a.tick(at, [&](auto, const person_t& p) { shown.push_back(p); ++joins; },
          [&](const std::string& n) { return std::any_of(shown.begin(), shown.end(), [&](auto& p) { return p.username == n; }); },
          [&](std::uint32_t s) { return std::any_of(shown.begin(), shown.end(), [&](auto& p) { return p.session_id.i == s; }); });
        leaves += due.leave;
        stops += due.stream_stop;
        starts += due.stream_start;
      }
    }
    int sounds() const { return joins + leaves + stops + starts; }
  };
}

TEST("someone updates: no other name, no sound") {
  check(arrivals_t<person_t>::is_given_name("User_a1b2c3") && arrivals_t<person_t>::is_given_name("User_a1b2c3_2") &&
    !arrivals_t<person_t>::is_given_name("User_1") && !arrivals_t<person_t>::is_given_name("jonz"), "knows a given name");
  {
    channel_t c; // both are in for a moment
    c.list({me, old, fresh});
    check(c.shown.size() == 2, "the new connection is not shown");
    c.until(400 * msec);
    c.a.stream_stopped(2, "jonz", c.at);
    c.list({me, fresh});
    c.list({me, named});
    c.until(800 * msec);
    c.starts += c.a.stream_started(3, "jonz");
    c.until(20000 * msec);
    check(c.sounds() == 0 && c.shown.size() == 2 && c.shown[1].username == "jonz", "the new way", c.sounds());
  }
  {
    channel_t c; // both share for a moment
    c.list({me, old, fresh});
    c.until(300 * msec);
    c.starts += c.a.stream_started(3, "");
    c.until(700 * msec);
    c.a.stream_stopped(2, "jonz", c.at);
    c.list({me, fresh});
    c.list({me, named});
    c.until(20000 * msec);
    check(c.sounds() == 0, "with two streams for a moment", c.sounds());
  }
  {
    channel_t c; // a lost connection, back after 1 s and named after 3 s. The stream's end is told first
    c.a.stream_stopped(2, "jonz", c.at);
    c.until(50 * msec);
    c.list({me});
    c.until(1000 * msec);
    c.list({me, fresh});
    check(c.shown.size() == 1, "not shown without its name");
    c.until(3000 * msec);
    c.list({me, named});
    c.until(4000 * msec);
    c.starts += c.a.stream_started(3, "jonz");
    c.until(20000 * msec);
    check(c.sounds() == 0, "a lost connection", c.sounds());
  }
}

TEST("who does not come back is heard, and everyone else") {
  {
    channel_t c;
    c.list({me});
    c.a.stream_stopped(2, "jonz", c.at);
    c.until(1400 * msec);
    check(c.sounds() == 0, "nothing for 1.4 s");
    c.until(1600 * msec);
    check(c.leaves == 1, "then that they left");
    c.until(20000 * msec);
    check(c.sounds() == 1, "once", c.sounds());
    c.list({me, {{4}, "jonz"}});
    check(c.joins == 1, "coming back later is heard");
  }
  {
    channel_t c;
    c.list({me});
    c.until(2000 * msec);
    c.list({me, {{4}, "somebody"}});
    check(c.joins == 1, "someone else coming meanwhile is heard");
    c.until(20000 * msec);
    check(c.leaves == 1, "and the one who left");
  }
  {
    channel_t c;
    c.a.stream_stopped(2, "jonz", c.at);
    c.until(500 * msec);
    check(c.stops == 1, "stopped sharing but stays: heard soon");
    c.starts += c.a.stream_started(3, "jonz");
    check(c.starts == 1, "and starting again");
  }
  {
    channel_t c;
    c.a.stream_stopped(2, "jonz", c.at);
    c.list({me});
    c.until(1200 * msec);
    c.list({me, named});
    c.until(20000 * msec);
    check(c.stops == 1 && c.sounds() == 1, "came back without the stream: its end is heard", c.sounds());
  }
  {
    channel_t c;
    c.shown = {me};
    c.list({me, fresh});
    c.until(1000 * msec);
    check(c.shown.size() == 1, "a given name is held back");
    c.until(4100 * msec);
    c.list({me, fresh});
    check(c.shown.size() == 2 && c.joins == 1, "for 4 s, then shown and heard once", c.joins);
  }
  {
    channel_t c;
    c.shown = {me};
    c.a.next_version_here = true;
    c.list({me, fresh});
    c.until(9000 * msec);
    c.list({me, fresh});
    check(c.shown.size() == 1, "our own next version stays out of the list however long it takes");
  }
  {
    channel_t c;
    c.shown = {me};
    c.list({me, fresh});
    c.starts += c.a.stream_started(3, "");
    c.list({me, named});
    check(c.joins == 1 && c.starts == 1, "someone new who shares at once: both are heard");
  }
  {
    channel_t c;
    c.shown = {me};
    c.list({me, fresh});
    c.until(500 * msec);
    c.list({me});
    c.until(9000 * msec);
    check(c.sounds() == 0 && c.shown.size() == 1, "gone before it had a name: never shown or heard");
  }
}
