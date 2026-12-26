// The parts of ECPS that need no window, sound or network, with made up packets and clocks. tests/run.sh runs it, each
// release does before it goes out. A new part like these (no fan modules, the time given from outside) belongs here too
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <map>
#include <random>
#include <unordered_map>
#include <vector>
#include "../client/frame_assembler.h"
#include "../client/send_limit.h"
#include "../client/stream_cursor.h"
#include "../client/voice_packet.h"
#include "../server/password_guard.h"

static int failed = 0;
static void check(bool ok, const char* what, double value) {
  std::printf("%s  %s (%.2f)\n", ok ? "ok    " : "FAILED", what, value);
  failed += !ok;
}
static constexpr std::uint64_t ms = 1'000'000;

// a stream with lost packets: what comes out is what went in, in order, and next to nothing is dropped
struct stream_result_t { int made = 0, shown = 0, wrong = 0; std::uint64_t dropped = 0, rebuilt = 0; };
static stream_result_t run_stream(double loss, bool resends) {
  std::mt19937 random(7);
  std::uniform_real_distribution<double> chance(0, 1);
  stream_result_t r;
  frame_assembler_t assembler;
  std::map<int, std::vector<std::uint8_t>> frames;
  std::multimap<std::uint64_t, std::function<void()>> line;
  std::uint64_t now = 1000 * ms;
  int last = -1;
  auto send = [&](int number, int index, std::uint64_t at) {
    if (chance(random) < loss) {
      return;
    }
    line.emplace(at, [&, number, index] {
      auto& data = frames[number];
      int count = (int)((data.size() + 1023) / 1024);
      frame_assembler_t::packet_t p;
      p.sequence = (std::uint16_t)(number & 0xfff);
      p.index = (std::uint16_t)index;
      std::vector<std::uint8_t> repair;
      if (index < count) {
        p.head = index == 0;
        p.possible = index == 0 ? (std::uint16_t)count : 0;
        p.keyframe = number == 0;
        p.data = data.data() + index * 1024;
        p.size = std::min<std::size_t>(1024, data.size() - index * 1024);
      }
      else {
        int parity = stream_fec_t::parity_count(count);
        stream_fec_t::header_t h {stream_fec_t::magic, 0, (std::uint16_t)parity, (std::uint16_t)count, (std::uint32_t)data.size()};
        repair.assign(sizeof(h) + 1024, 0);
        std::memcpy(repair.data(), &h, sizeof(h));
        for (int i = index - count; i < count; i += parity) {
          for (std::size_t b = 0; b < stream_fec_t::packet_length(i, count, data.size()); ++b) {
            repair[sizeof(h) + b] ^= data[i * 1024 + b];
          }
        }
        p.parity = true;
        p.data = repair.data();
        p.size = repair.size();
      }
      assembler.on_packet(p, now);
    });
  };
  assembler.set_rtt_ms(30);
  assembler.on_frame = [&](const frame_assembler_t::frame_t& f) {
    int number = last + 1;
    while ((number & 0xfff) != f.sequence) {
      ++number;
    }
    last = number;
    ++r.shown;
    auto& data = frames[number];
    r.wrong += f.size != data.size() || std::memcmp(f.data, data.data(), f.size) != 0;
  };
  assembler.on_request = [&](std::uint16_t sequence, const std::vector<std::uint16_t>& missing) {
    if (!resends) {
      return;
    }
    int number = last + 1;
    while ((number & 0xfff) != sequence) {
      ++number;
    }
    for (auto index : missing) {
      send(number, index, now + 30 * ms);
    }
  };
  // past 4096, where the frames' numbers start over
  constexpr int total = 4300;
  for (; r.made < total || !line.empty(); now += ms) {
    if (r.made < total && now >= (1000 + r.made * 16ull) * ms) {
      auto& data = frames[r.made];
      data.resize(3000 + random() % 30000);
      for (auto& byte : data) {
        byte = (std::uint8_t)random();
      }
      int count = (int)((data.size() + 1023) / 1024);
      for (int i = 0; i < count + stream_fec_t::parity_count(count); ++i) {
        send(r.made, i, now + 15 * ms + i * ms / 10);
      }
      ++r.made;
    }
    while (!line.empty() && line.begin()->first <= now) {
      auto f = std::move(line.begin()->second);
      line.erase(line.begin());
      f();
    }
    assembler.poll(now);
  }
  r.dropped = assembler.stats.dropped;
  r.rebuilt = assembler.stats.rebuilt;
  return r;
}

static void test_stream() {
  auto clean = run_stream(0, true);
  check(clean.shown == clean.made && !clean.wrong, "stream without loss: every frame, whole", clean.shown);
  auto lossy = run_stream(0.02, true);
  check(!lossy.wrong && lossy.shown >= lossy.made * 0.998, "stream with 2% loss: frames that got through", lossy.shown * 100.0 / lossy.made);
  auto repair = run_stream(0.01, false);
  check(!repair.wrong && repair.rebuilt > 100, "lost packets rebuilt without asking again", (double)repair.rebuilt);
}

static void test_stream_restart() {
  int worst = 0;
  for (int behind : {5, 40, 300, 1500}) {
    frame_assembler_t assembler;
    std::vector<std::uint8_t> data(500, 1);
    std::uint64_t now = 1000 * ms;
    int shown = 0, first = 1000;
    assembler.on_frame = [&](const auto&) { ++shown; };
    assembler.on_request = [](auto, const auto&) {};
    auto frame = [&](int number) {
      frame_assembler_t::packet_t p;
      p.sequence = (std::uint16_t)(number & 0xfff);
      p.head = true;
      p.possible = 1;
      p.data = data.data();
      p.size = data.size();
      assembler.on_packet(p, now);
      now += 16 * ms;
    };
    for (int i = 0; i < 5; ++i) {
      frame(2000 + i);
    }
    shown = 0;
    for (int i = 0; i < 120; ++i) {
      frame(2000 - behind + i);
      first = shown && first == 1000 ? i : first;
    }
    worst = std::max(worst, first);
  }
  check(worst <= 10, "sharer started again with older numbers: frames until the picture", worst);
}

// frames that left evenly and came unevenly are shown evenly
static void test_playout() {
  std::mt19937 random(3);
  playout_t playout;
  std::uint64_t other_clock = 5'000'000 * ms, before = 0;
  double worst = 0;
  int late = 0;
  for (int i = 0; i < 1800; ++i) {
    std::uint64_t made = other_clock + i * 16 * ms, came = 1000 * ms + i * 16 * ms + random() % (20 * ms);
    std::uint64_t due = playout.due(made, came);
    if (i > 900) {
      worst = std::max(worst, std::abs((double)(due - before) / ms - 16.0));
      late += due < came;
    }
    before = due;
  }
  check(worst < 1.0, "20 ms of jitter: most a frame's time is off, ms", worst);
  check(late < 20, "of 900 frames, came after their time", late);
}

static void test_cursor() {
  auto x_at = [](double t) { return 0.5 + 0.4 * std::sin(t / 250); };
  std::mt19937 random(1);
  stream_cursor_t cursor;
  std::vector<std::pair<double, double>> pictures, points;
  std::size_t picture = 0, point = 0;
  double shown = 0, sum = 0, next = 0;
  int n = 0;
  for (int t = 0; t < 8000; ++t) {
    if (t % 8 == 0) {
      points.push_back({t + 15.0 + random() % 4, x_at(t)});
    }
    if (t >= next) {
      pictures.push_back({t + 55.0 + random() % 5, t});
      next += 1000.0 / 60;
    }
    for (; point < points.size() && points[point].first <= t; ++point) {
      cursor.add({(float)points[point].second, 0.5f, true}, (std::uint64_t)(points[point].first * ms));
    }
    for (; picture < pictures.size() && pictures[picture].first <= t; ++picture) {
      shown = pictures[picture].second;
      cursor.picture_shown((std::uint64_t)((shown + 15) * ms), t * ms);
    }
    stream_cursor_t::point_t p;
    if (t > 2000 && t % 8 == 0 && cursor.at(t * ms, false, p)) {
      double off = (p.x - x_at(shown)) * 1920;
      sum += off * off;
      ++n;
    }
  }
  check(n > 700 && std::sqrt(sum / n) < 25, "mouse against the picture, pixels off", std::sqrt(sum / std::max(n, 1)));
  stream_cursor_t::point_t p;
  check(!cursor.at(20'000 * ms, false, p), "mouse is gone when the sharer went quiet", 0);
}

// an encoder that gives twice the bitrate: what goes out stays at what was chosen
static void test_send_limit() {
  send_limit_t limit;
  double bitrate = 12e6, bits = 0;
  int frames = 0;
  for (int i = 0; i < 60 * 30; ++i) {
    if (limit.allows(bitrate, 1000 * ms + i * 1000ull * ms / 60)) {
      std::uint64_t bytes = (std::uint64_t)(bitrate * 2 / 60 / 8);
      limit.sent(bytes);
      bits += bytes * 8.0;
      ++frames;
    }
  }
  check(std::abs(bits / 30 / bitrate - 1.0) < 0.06, "encoder twice over the bitrate: sent, of the chosen one", bits / 30 / bitrate);
  send_limit_t fine;
  int left_out = 0;
  for (int i = 0; i < 60 * 30; ++i) {
    left_out += !fine.allows(bitrate, 1000 * ms + i * 1000ull * ms / 60);
    fine.sent((std::uint64_t)(bitrate / 60 / 8));
  }
  check(left_out == 0, "encoder at the bitrate: frames left out", left_out);
}

static void test_voice() {
  std::vector<std::uint8_t> a(80, 3), b(300, 5), now(120, 7), out;
  now[0] = 0x78; // one frame
  voice_packet::copy_t copies[] = {{1, a.data(), a.size()}, {2, b.data(), b.size()}}, back[8];
  voice_packet::pack(out, now.data(), now.size(), copies, 2);
  auto found = voice_packet::unpack(out.data(), out.size(), back, 8);
  bool same = found == 2 && back[0].back == 1 && back[1].back == 2 && back[0].size == a.size() && back[1].size == b.size() &&
    !std::memcmp(back[0].data, a.data(), a.size()) && !std::memcmp(back[1].data, b.data(), b.size());
  check(same, "voice packet: its copies of earlier ones come back", (double)found);
  // from the network anything can come: cut and changed ones must never read past the end (run.sh has the checks on)
  std::mt19937 random(5);
  std::size_t sum = 0;
  for (int i = 0; i < 200'000; ++i) {
    std::vector<std::uint8_t> bad(out.begin(), out.begin() + random() % (out.size() + 1));
    for (int k = random() % 4; k > 0 && !bad.empty(); --k) {
      bad[random() % std::min<std::size_t>(bad.size(), 130)] = (std::uint8_t)random();
    }
    for (std::size_t c = 0, n = voice_packet::unpack(bad.data(), bad.size(), back, 8); c < n; ++c) {
      sum += back[c].data[back[c].size - 1];
    }
  }
  check(true, "voice packet: broken ones are read safely", (double)(sum & 1));
}

// frames of nonsense from the network: nothing is read or written out of bounds
static void test_stream_nonsense() {
  std::mt19937 random(9);
  frame_assembler_t assembler;
  std::size_t bytes = 0;
  assembler.on_frame = [&](const frame_assembler_t::frame_t& f) { bytes += f.size ? f.data[f.size - 1] : 0; };
  assembler.on_request = [](auto, const auto&) {};
  std::uint64_t now = 1000 * ms;
  for (int i = 0; i < 100'000; ++i) {
    std::vector<std::uint8_t> data;
    data.reserve(1100); // an empty packet has an address too
    data.resize(random() % 1100);
    for (auto& byte : data) {
      byte = (std::uint8_t)random();
    }
    frame_assembler_t::packet_t p;
    p.sequence = (std::uint16_t)(random() % 8 ? i / 20 & 0xfff : random() & 0xfff);
    p.parity = random() % 3 == 0;
    p.index = (std::uint16_t)(random() % (random() % 9 ? 24 : 0x1000));
    p.head = p.index == 0 && !p.parity;
    p.possible = p.head ? (std::uint16_t)(random() % 30) : 0;
    if (p.parity && data.size() >= sizeof(stream_fec_t::header_t)) {
      stream_fec_t::header_t h {stream_fec_t::magic, (std::uint8_t)(random() & 3), (std::uint16_t)(random() % 70),
        (std::uint16_t)(random() % 30), (std::uint32_t)(random() % 40000)};
      std::memcpy(data.data(), &h, sizeof(h));
    }
    p.data = data.data();
    p.size = data.size();
    assembler.on_packet(p, now);
    now += ms;
    assembler.poll(now);
  }
  check(true, "stream packets of nonsense are read safely", (double)(bytes & 1));
}

static void test_password() {
  password_guard_t guard;
  auto key = password_guard_t::key(1, 2);
  std::uint64_t now = 1000 * ms, day = 24 * 3600 * 1000ull * ms;
  int tries = 0;
  for (std::uint64_t end = now + day; now < end; now += 1000 * ms) {
    if (guard.may_try(key, now)) {
      guard.failed(key, now);
      ++tries;
    }
  }
  check(tries < 1500, "wrong passwords one address can try in a day", tries);
  check(guard.may_try(password_guard_t::key(3, 2), now), "another address is not held up", 0);
}

int main() {
  test_stream();
  test_stream_restart();
  test_stream_nonsense();
  test_playout();
  test_cursor();
  test_send_limit();
  test_voice();
  test_password();
  std::printf(failed ? "%d FAILED\n" : "all passed\n", failed);
  return failed != 0;
}
