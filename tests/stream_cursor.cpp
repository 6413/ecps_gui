#include "test.h"
#include "../client/stream_cursor.h"

TEST("mouse of a stream") {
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
