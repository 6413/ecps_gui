#pragma once
// Voice packets with copies of the ones before them.
//
// Each voice packet is one Opus packet (20 ms). To survive lost packets, copies of the previous 1..3 packets ride
// along in it, inside the Opus packet's own padding: Opus lets a packet say "1 frame, then N bytes of padding", and
// every decoder skips that padding. So a client that knows nothing of the copies decodes the packet as before, and
// one that does reads them back and plays a lost packet at full quality when the next one arrives.
//
// Only a single frame packet (code 0, what the encoder gives for 20 ms) is rewritten. It becomes code 3 with one
// frame, constant size, padding on:
//   [TOC | 3] [0x40 | 1] [padding size bytes] [the frame] [padding]
// The padding holds: magic (2 bytes), copy count, then per copy: how many packets back (1 byte), size (2 bytes,
// little endian), the copy's Opus packet.

#include <cstdint>
#include <cstring>
#include <vector>

namespace voice_packet {
  inline constexpr std::uint8_t magic0 = 0xEC, magic1 = 0x5A;
  // what a packet is allowed to grow to with its copies (well under one UDP datagram)
  inline constexpr std::size_t max_size = 1100;

  struct copy_t {
    std::uint16_t back = 0;
    const std::uint8_t* data = nullptr;
    std::size_t size = 0;
  };

  // opus with the copies in its padding, into out. Copies that don't fit are left out (the oldest first); a packet
  // that isn't a single frame goes out as it is
  inline void pack(std::vector<std::uint8_t>& out, const std::uint8_t* opus, std::size_t size, const copy_t* copies,
    std::size_t copy_count) {
    out.assign(opus, opus + size);
    if (size < 1 || (opus[0] & 3) != 0 || copy_count == 0) {
      return;
    }
    std::size_t frame = size - 1;
    // the padding's own size: 3 bytes of head, then 3 + size per copy
    std::size_t padding = 3;
    std::size_t used = 0;
    for (; used < copy_count; ++used) {
      std::size_t add = 3 + copies[used].size;
      // 2 bytes of code 3 header, up to 5 bytes saying the padding's size
      if (1 + 1 + 5 + frame + padding + add > max_size || copies[used].size > 0xffff) {
        break;
      }
      padding += add;
    }
    if (used == 0) {
      return;
    }
    out.clear();
    out.push_back((std::uint8_t)(opus[0] | 3));
    out.push_back(0x40 | 1);
    for (std::size_t left = padding; ; ) {
      if (left > 254) {
        out.push_back(255);
        left -= 254;
        continue;
      }
      out.push_back((std::uint8_t)left);
      break;
    }
    out.insert(out.end(), opus + 1, opus + size);
    out.push_back(magic0);
    out.push_back(magic1);
    out.push_back((std::uint8_t)used);
    for (std::size_t i = 0; i < used; ++i) {
      out.push_back((std::uint8_t)copies[i].back);
      out.push_back((std::uint8_t)(copies[i].size & 0xff));
      out.push_back((std::uint8_t)(copies[i].size >> 8));
      out.insert(out.end(), copies[i].data, copies[i].data + copies[i].size);
    }
  }

  // the copies a packet carries (none for a packet from an older client). They point into data
  inline std::size_t unpack(const std::uint8_t* data, std::size_t size, copy_t* copies, std::size_t capacity) {
    if (size < 3 || (data[0] & 3) != 3 || !(data[1] & 0x40) || (data[1] & 0x3f) != 1) {
      return 0;
    }
    std::size_t at = 2;
    std::size_t padding = 0;
    while (true) {
      if (at >= size) {
        return 0;
      }
      std::uint8_t v = data[at++];
      if (v == 255) {
        padding += 254;
        continue;
      }
      padding += v;
      break;
    }
    if (padding < 3 || padding > size - at) {
      return 0;
    }
    const std::uint8_t* p = data + size - padding;
    const std::uint8_t* end = data + size;
    if (p[0] != magic0 || p[1] != magic1) {
      return 0;
    }
    std::size_t count = p[2];
    p += 3;
    std::size_t found = 0;
    for (std::size_t i = 0; i < count && found < capacity; ++i) {
      if (end - p < 3) {
        break;
      }
      copy_t c;
      c.back = p[0];
      c.size = (std::size_t)p[1] | ((std::size_t)p[2] << 8);
      p += 3;
      if ((std::size_t)(end - p) < c.size || c.back == 0 || c.size == 0) {
        break;
      }
      c.data = p;
      p += c.size;
      copies[found++] = c;
    }
    return found;
  }
}
