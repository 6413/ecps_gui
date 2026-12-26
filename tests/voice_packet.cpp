#include "test.h"
#include "../client/voice_packet.h"

TEST("voice packets") {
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
