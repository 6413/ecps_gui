#include "test.h"
#include "../client/frame_assembler.h"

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

TEST("a stream arrives") {
  auto clean = run_stream(0, true);
  check(clean.shown == clean.made && !clean.wrong, "stream without loss: every frame, whole", clean.shown);
  auto lossy = run_stream(0.02, true);
  check(!lossy.wrong && lossy.shown >= lossy.made * 0.998, "stream with 2% loss: frames that got through", lossy.shown * 100.0 / lossy.made);
  auto repair = run_stream(0.01, false);
  check(!repair.wrong && repair.rebuilt > 100, "lost packets rebuilt without asking again", (double)repair.rebuilt);
}

TEST("a stream starts again") {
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

// frames of nonsense from the network: nothing is read or written out of bounds
TEST("broken stream packets") {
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

// frames that left evenly and came unevenly are shown evenly
TEST("even display") {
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

// The network stands still for 130 ms at some seconds, all that waited comes at once. How long the picture is held a while
// after the last one, and the most a frame's time is off from the one before while that goes down
static std::pair<double, double> held_after(std::vector<int> stalls, int seconds) {
  playout_t playout;
  std::uint64_t before = 0;
  double worst = 0;
  for (int i = 0; i < (stalls.back() + seconds) * 60; ++i) {
    std::uint64_t at = 1000 * ms + i * 1000ull * ms / 60, came = at + (i % 3) * ms;
    for (int s : stalls) {
      std::uint64_t from = 1000 * ms + s * 1000ull * ms, to = from + 130 * ms;
      came = at >= from && at < to ? to : came;
    }
    std::uint64_t due = playout.due(at, came);
    if (i > (stalls.back() + 1) * 60) {
      worst = std::max(worst, std::abs((double)(due - before) / ms - 1000.0 / 60));
    }
    before = due;
  }
  return {playout.margin_ms(), worst};
}
TEST("held after a stall") {
  auto [once, off] = held_after({20}, 30);
  check(held_after({20}, 5).first > 60, "5 s after a stall it is still held, ms", held_after({20}, 5).first);
  check(once < 15, "30 s after a single stall, ms", once);
  check(off < 3.5, "most a frame's time is off meanwhile, ms", off);
  double often = held_after({20, 50, 80}, 25).first;
  check(often > 60, "stalls that come every 30 s find it held, ms", often);
}

// another sharer's stream comes in the middle of this one: its first frame is told apart, so the viewer waits for a
// whole picture of it even when the stream renews itself bit by bit
TEST("another stream") {
  frame_assembler_t assembler;
  int first = 0, others = 0, frames = 0;
  assembler.on_frame = [&](const frame_assembler_t::frame_t& f) {
    ++frames;
    first += f.other_stream;
    others += f.other_stream && !(f.sequence == 10 || f.sequence == 2000);
  };
  std::vector<std::uint8_t> bytes(300, 7);
  std::uint64_t now = 1000 * ms;
  auto send = [&](std::uint16_t sequence) {
    frame_assembler_t::packet_t p;
    p.sequence = sequence;
    p.head = true;
    p.possible = 1;
    p.data = bytes.data();
    p.size = bytes.size();
    assembler.on_packet(p, now += 16 * ms);
  };
  for (int i = 0; i < 5; ++i) {
    send(10 + i);
  }
  for (int i = 0; i < 5; ++i) {
    send(2000 + i);
  }
  check(frames == 10, "frames of two streams, handed on", frames);
  check(first == 2 && others == 0, "first frames told apart", first);
}
