#pragma once

// only what gui_std.h has too: this comes after the imports, where clang takes no new standard header
#include <array>
#include <cstdint>
#include <mutex>

// The sharer's mouse pointer as a viewer sees it. It comes on its own, not in the picture, and was drawn as soon as it
// came. The picture is spread out by the sharer, held to be shown evenly, decoded and waits for its turn to be drawn:
// the pointer was ahead of what it points at, by more or less as that changed. Now it is shown as late as the picture.
// Times are in ns, precise_now_ns. The network's thread adds, the gui's reads
struct stream_cursor_t {
  struct point_t {
    float x = 0, y = 0;   // 0..1 on the shared screen
    bool visible = false;
  };

  void reset() {
    std::lock_guard<std::mutex> lock(mutex);
    count = 0;
    late = 0;
    interval = 0;
    last_shown = 0;
  }

  void add(point_t p, std::uint64_t now) {
    std::lock_guard<std::mutex> lock(mutex);
    samples[count++ % samples.size()] = {p, now};
  }

  // a picture was put on the screen that came, or would have come the fastest way, at came
  void picture_shown(std::uint64_t came, std::uint64_t now) {
    std::lock_guard<std::mutex> lock(mutex);
    double ms = now > came ? std::min((now - came) / 1e6, most_ms) : 0.0;
    double gap = (now - last_shown) / 1e6;
    // slowly: the pointer must not jump about with a single late picture
    late = last_shown ? late + (ms - late) * 0.05 : ms;
    if (last_shown && gap < 200.0) {
      interval = interval ? interval + (gap - interval) * 0.05 : gap;
    }
    last_shown = now;
  }

  // How far behind it is shown. A picture stays for a whole interval while the pointer moves on: half of it more, so it is
  // as much behind as ahead of the picture
  double held_ms() {
    std::lock_guard<std::mutex> lock(mutex);
    return held();
  }

  // false: there is none to draw. at_once: not held back, for a viewer who moves it
  bool at(std::uint64_t now, bool at_once, point_t& out) {
    std::lock_guard<std::mutex> lock(mutex);
    // the sharer repeats itself every second, silence means it stopped
    // (the newest can be from after now, it is added by another thread)
    if (!count || now > get(count - 1).at + 3'000'000'000ull) {
      return false;
    }
    std::uint64_t then = now - (at_once ? 0 : (std::uint64_t)(held() * 1e6));
    std::size_t oldest = count > samples.size() ? count - samples.size() : 0;
    std::size_t i = count - 1;
    while (i > oldest && get(i).at > then) {
      --i;
    }
    const auto& from = get(i);
    if (from.at > then) {
      return false;
    }
    out = from.point;
    if (out.visible && i + 1 < count && get(i + 1).point.visible) {
      // on the way to the next one. One that rested first starts moving only right before it
      const auto& to = get(i + 1);
      std::uint64_t span = std::min<std::uint64_t>(to.at - from.at, 20'000'000ull);
      std::uint64_t start = to.at - span;
      if (span && then > start) {
        float part = (float)((double)(then - start) / (double)span);
        out.x += (to.point.x - out.x) * part;
        out.y += (to.point.y - out.y) * part;
      }
    }
    return out.visible;
  }

private:
  static constexpr double most_ms = 400.0;
  struct sample_t {
    point_t point;
    std::uint64_t at = 0;
  };
  const sample_t& get(std::size_t i) const { return samples[i % samples.size()]; }
  double held() const { return late + std::min(interval * 0.5, 20.0); }

  std::mutex mutex;
  // a second at 125 a second, more than most_ms
  std::array<sample_t, 128> samples {};
  std::size_t count = 0;
  double late = 0, interval = 0;
  std::uint64_t last_shown = 0;
};
