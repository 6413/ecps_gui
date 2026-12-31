#pragma once

// Puts the shared screen's frames back together from their 1 KB UDP packets and hands them on in order.
//
// A lost packet is asked for again (the server keeps the last frames and sends them again) and the frame waits for it
// for a few round trips, as long as resends have been taking. Frames after it are held meanwhile, they refer to it. Only a frame that still isn't whole
// then is dropped, and the frame after a dropped one is marked, so the viewer waits for a keyframe instead of decoding
// it into blocks.
//
// What can be lost and how it is noticed (packets come in order, so a hole below a newer packet is a loss):
//   a packet in the middle   a newer packet of the same frame came
//   the last packets         a newer frame started, or the frame has been quiet for a while
//   the first packet         it holds the packet count and the keyframe flag: asked for like any other
//   a whole frame            a newer frame started: its first packet is asked for, which gives the count
//
// Repair packets (stream_fec_t): after a frame's packets the sharer sends about a tenth more, each the XOR of every
// Pth packet of the frame (P of them). A packet lost from a group is rebuilt here at once from the others and the
// group's repair packet, without the round trip of a resend; a burst of up to P packets in a row is spread over P
// groups, one each, and comes back whole. Resends still cover what that can't.
//
// No sockets or clocks here: on_packet and poll get the time, requests and frames go out through the callbacks.
// Not thread safe, call it from one thread.

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <functional>
#include <vector>

// what a repair packet carries, shared by the sharer that makes it and the viewer that uses it. Its number (the
// "current" of the header) is the frame's packet count + its group, past the frame's own packets. It is 10 bytes
// longer than a full packet: viewers before it skip packets over 1 KB, the server relays it like any other
//
// With flag_timestamp the repair packet ends with 8 more bytes after the parity: when the sharer's encoder gave the
// frame (its own clock, ns). Viewers before it read the parity at the same place and leave the rest
struct stream_fec_t {
  static constexpr std::uint8_t magic = 0xfe;
  static constexpr std::uint8_t flag_keyframe = 1;
  static constexpr std::uint8_t flag_timestamp = 2;
  static constexpr std::size_t packet_bytes = 0x400;
  static constexpr std::uint16_t max_parity = 64;
#pragma pack(push, 1)
  struct header_t {
    std::uint8_t magic;
    std::uint8_t flags;            // flag_keyframe: what the frame's first packet says, for when that one is rebuilt
    std::uint16_t parity_count;    // P: the groups, a packet i is in group i % P
    std::uint16_t packet_count;    // the frame's packets
    std::uint32_t frame_bytes;     // the frame's size, which gives the length of its last packet
  };
#pragma pack(pop)
  // about a tenth, at least one. 0 for a frame whose repair packets wouldn't fit in the 12 bit packet number
  static std::uint16_t parity_count(std::uint32_t packets) {
    if (packets == 0) {
      return 0;
    }
    std::uint32_t p = std::min<std::uint32_t>((packets + 9) / 10, max_parity);
    return packets + p > 0xfff ? 0 : (std::uint16_t)p;
  }
  // packet i's bytes: full ones, the last one what is left. The repair XOR counts the rest of it as zeros
  static std::size_t packet_length(std::uint32_t index, std::uint32_t packets, std::size_t frame_bytes) {
    return index + 1 < packets ? packet_bytes : frame_bytes - (std::size_t)(packets - 1) * packet_bytes;
  }
};

struct frame_assembler_t {
  static constexpr std::uint16_t sequence_mask = 0xfff;   // frames are numbered in 12 bits
  static constexpr std::size_t packet_bytes = 0x400;
  static constexpr std::size_t max_packets = 0x4000;      // 16 MB frames, room for lossless keyframes
  // frames held at once: enough for a resend at a high ping (24 frames at 60 fps is 400 ms)
  static constexpr std::size_t slot_count = 24;
  // a frame this far ahead of the one being waited for means the stream restarted (another sharer, a reconnect)
  static constexpr std::uint16_t restart_distance = 64;
  static constexpr std::size_t max_request_indices = 400; // what one request packet carries

  struct packet_t {
    std::uint16_t sequence = 0;
    std::uint16_t index = 0;
    bool head = false;            // index 0 carries the packet count and the keyframe flag
    std::uint16_t possible = 0;   // packets in the frame, from the head
    bool keyframe = false;
    bool parity = false;          // a repair packet (stream_fec_t): data starts with its header
    const std::uint8_t* data = nullptr;
    std::size_t size = 0;
  };

  struct frame_t {
    std::uint16_t sequence;
    const std::uint8_t* data;
    std::size_t size;
    bool keyframe;
    bool after_loss;   // a frame before it was dropped: it refers to something missing
    bool recovered;    // whole only because lost packets came again
    bool timed;                  // the sharer said when it made the frame
    std::uint64_t sender_ns;     // that time, on the sharer's clock
    bool other_stream;           // the first of another stream: nothing before it helps, not even with intra refresh
  };

  struct stats_t {
    std::uint64_t packets = 0;          // different packets that arrived
    std::uint64_t duplicates = 0;       // arrived twice (a resend of one that had come after all)
    std::uint64_t late = 0;             // for a frame already handed on or dropped
    std::uint64_t frames = 0;           // handed on
    std::uint64_t recovered = 0;        // of those, whole thanks to resends
    std::uint64_t dropped = 0;          // given up on
    std::uint64_t dropped_head = 0;     // of those, without their first packet
    std::uint64_t dropped_packets = 0;  // packets missing from the dropped ones
    std::uint64_t requests = 0;         // resend requests sent
    std::uint64_t requested_packets = 0;
    std::uint64_t resent = 0;           // lost packets that came again
    std::uint64_t restarts = 0;
    std::uint64_t repair_packets = 0;   // repair packets that arrived
    std::uint64_t rebuilt = 0;          // lost packets rebuilt from them
    std::uint64_t rebuilt_frames = 0;   // frames whole only thanks to that (without waiting for a resend)
    std::uint64_t stamped_repairs = 0;  // repair packets with the sharer's time in them
    std::uint64_t timed_frames = 0;     // frames handed on with that time
    std::uint64_t unstamped_frames = 0; // the stream is stamped but the time didn't come within stamp_wait_ns
    std::uint64_t late_repairs = 0;     // repair packets for a frame already handed on
    std::uint64_t late_repair_ns = 0;   // how much after it was handed on, summed
  };

  std::function<void(const frame_t&)> on_frame;
  std::function<void(std::uint16_t sequence, const std::vector<std::uint16_t>& missing)> on_request;
  stats_t stats;

  // round trip to the server in ms: how long a resend takes. 0 (not known yet) counts as 50 ms
  void set_rtt_ms(double rtt) { rtt_ns = rtt > 0 ? (std::uint64_t)(rtt * 1e6) : 50'000'000ull; }

  // a different stream: whatever was waiting is thrown away and the next packet starts over
  void reset() {
    for (auto& slot : slots) {
      slot.clear();
    }
    timed_stream = false;
    started = false;
    loss_pending = true;
    stream_new = true;
    behind_frames = 0;
  }

  void on_packet(const packet_t& p, std::uint64_t now) {
    clock_now = now;
    std::uint16_t sequence = p.sequence & sequence_mask;
    if (!started) {
      started = true;
      next = sequence;
      newest = sequence;
    }
    std::uint16_t ahead = distance(next, sequence);
    if (ahead > sequence_mask / 2) {
      // a repair packet for a frame already handed on: not a resend, it says nothing of how late resends come
      if (p.parity) {
        ++stats.late_repairs;
        if (now > handed_at) {
          stats.late_repair_ns += now - handed_at;
        }
        // The sharer stamps its frames: from now on a whole frame waits a moment for its repair packet. Without a
        // loss every frame is whole before its repair packets come, and was handed on before one was ever read: the
        // stream was never seen as stamped and nothing was evened out
        if (p.size >= sizeof(stream_fec_t::header_t) + packet_bytes + sizeof(std::uint64_t)) {
          stream_fec_t::header_t h;
          std::memcpy(&h, p.data, sizeof(h));
          if (h.magic == stream_fec_t::magic && (h.flags & stream_fec_t::flag_timestamp)) {
            timed_stream = true;
          }
        }
        return;
      }
      // behind what was handed on: a resend that came too late, or a duplicate
      ++stats.late;
      if (!numbering_went_back(sequence, now)) {
        learn_lateness(sequence, now);
        return;
      }
      ++stats.restarts;
      reset();
      started = true;
      next = sequence;
      newest = sequence;
      ahead = 0;
    }
    behind_frames = 0;
    if (ahead >= restart_distance) {
      ++stats.restarts;
      reset();
      started = true;
      next = sequence;
      newest = sequence;
      ahead = 0;
    }
    // no room for it: the oldest frames are given up on until there is
    while (ahead >= slot_count) {
      drop_next(now);
      ahead = distance(next, sequence);
    }
    if (distance(newest, sequence) <= sequence_mask / 2) {
      newest = sequence;
    }
    if (p.parity) {
      on_parity(sequence, p, now);
      return;
    }
    if (p.index >= max_packets || (p.size != packet_bytes && p.size > packet_bytes)) {
      return;
    }

    slot_t& slot = slot_for(sequence, now);
    if (slot.got[p.index]) {
      ++stats.duplicates;
    }
    else {
      std::size_t end = (std::size_t)p.index * packet_bytes + p.size;
      if (slot.data.size() < (std::size_t)(p.index + 1) * packet_bytes) {
        slot.data.resize((std::size_t)(p.index + 1) * packet_bytes);
      }
      std::memcpy(slot.data.data() + (std::size_t)p.index * packet_bytes, p.data, p.size);
      slot.got[p.index] = 1;
      ++slot.received;
      ++stats.packets;
      if (slot.requests) {
        // one from below a newer packet: it was asked for
        if (p.index < slot.highest) {
          ++stats.resent;
          if (!slot.resent_arrived) {
            learn_resend(now - slot.first_request_at);
          }
        }
        slot.resent_arrived = true;
      }
      if (p.size != packet_bytes) {
        // the short packet is the last one
        slot.count = p.index + 1;
        slot.bytes = end;
      }
      else if (slot.count > 0 && p.index == slot.count - 1) {
        slot.bytes = end;
      }
    }
    if (p.head) {
      slot.keyframe = p.keyframe;
      if (p.possible > 0 && p.possible <= max_packets) {
        slot.count = p.possible;
        // a last packet of exactly 1 KB that came before the head
        if (slot.got[slot.count - 1] && slot.bytes == 0) {
          slot.bytes = (std::size_t)slot.count * packet_bytes;
        }
      }
    }
    slot.highest = std::max(slot.highest, p.index);
    slot.last_packet_at = now;
    repair(slot);
    deliver();
    poll(now);
  }

  // call often (every few ms): asks for lost packets and gives up on frames that waited too long
  void poll(std::uint64_t now) {
    clock_now = now;
    if (!started) {
      return;
    }
    // a whole frame held for its repair packet (the time it was made is in it) that didn't come
    deliver();
    // the learned extra wait fades when resends come in time again: a busy moment shouldn't slow losses for good
    if (extra_ns && now - extra_since > 10'000'000'000ull) {
      extra_ns /= 2;
      extra_since = now;
    }
    std::uint16_t span = distance(next, newest);
    // everything that came was handed on: next is one past the newest, nothing waits
    if (span > sequence_mask / 2) {
      return;
    }
    for (std::uint16_t i = 0; i <= span && i < slot_count; ++i) {
      std::uint16_t sequence = (next + i) & sequence_mask;
      slot_t& slot = slot_for(sequence, now);
      bool newer_exists = i < span;
      missing.clear();
      collect_missing(slot, newer_exists, now);
      if (missing.empty()) {
        slot.stalled_since = 0;
        continue;
      }
      if (slot.stalled_since == 0) {
        slot.stalled_since = now;
      }
      // in order they come within a fraction of a ms of each other; a short pause lets a reordered one land first
      bool due = now - slot.stalled_since >= hole_delay_ns &&
        (slot.requests == 0 || now - slot.requested_at >= retry_ns());
      bool last_wait = now - slot.stalled_since >= give_up_ns(); // only what was asked for already is waited for
      bool again = due && slot.requests < max_requests && !last_wait;
      // Seen missing only after the last request (a second hole, or the rest of a frame whose first packet had to say
      // how many there are): asked for now, not a round trip later. The server passes on one request each 5 ms
      if (!again && !last_wait && slot.requests && now - slot.requested_at >= more_delay_ns) {
        std::erase_if(missing, [&](std::uint16_t index) { return slot.asked[index] != 0; });
        again = !missing.empty();
        if (again) {
          --slot.requests; // not one of the tries
        }
      }
      if (again && on_request) {
        if (missing.size() > max_request_indices) {
          missing.resize(max_request_indices);
        }
        on_request(sequence, missing);
        for (std::uint16_t index : missing) {
          slot.asked[index] = 1;
        }
        if (slot.first_request_at == 0) {
          slot.first_request_at = now;
        }
        ++slot.requests;
        slot.requested_at = now;
        ++stats.requests;
        stats.requested_packets += missing.size();
      }
    }
    // the frame everything waits on: given up on once its resends had their time
    while (started) {
      slot_t& slot = slots[next % slot_count];
      bool waiting = slot.used && slot.sequence == next && slot.stalled_since != 0;
      if (!waiting || now - slot.stalled_since < give_up_ns()) {
        break;
      }
      // the last request gets its time too: many were given up on a few ms before it was answered
      if (slot.requests && now - slot.requested_at < retry_ns()) {
        break;
      }
      drop_next(now);
    }
  }

  // how long the oldest frame has been waiting for packets, 0 when nothing waits
  std::uint64_t waiting_ns(std::uint64_t now) const {
    const slot_t& slot = slots[next % slot_count];
    return started && slot.used && slot.sequence == next && slot.stalled_since ? now - slot.stalled_since : 0;
  }

private:
  // Frame after frame comes with numbers behind the one waited for, and nothing else: this is another stream. Packets of
  // the stream watched before can still be on the way when the watch changes, they come after the reset and it starts
  // from their numbers. The new stream's then counted as late until they caught up, no picture for up to half a minute.
  // Resends of old frames are no such row: they come between packets that are not late
  bool numbering_went_back(std::uint16_t sequence, std::uint64_t now) {
    if (behind_frames == 0) {
      behind_since = now;
      behind_last = sequence;
      behind_frames = 1;
    }
    else if (sequence != behind_last && distance(behind_last, sequence) < restart_distance) {
      behind_last = sequence;
      ++behind_frames;
    }
    return behind_frames >= 8 && now - behind_since >= 100'000'000ull;
  }
  std::uint32_t behind_frames = 0;
  std::uint16_t behind_last = 0;
  std::uint64_t behind_since = 0;

  struct slot_t {
    bool used = false;
    std::uint16_t sequence = 0;
    std::vector<std::uint8_t> data;
    std::vector<std::uint8_t> got = std::vector<std::uint8_t>(max_packets);
    std::vector<std::uint8_t> asked = std::vector<std::uint8_t>(max_packets);   // asked for again
    std::uint32_t received = 0;
    std::int32_t count = -1;     // packets in the frame, -1 until the head or the short last packet says
    std::size_t bytes = 0;       // the frame's size, once its last packet is here
    bool keyframe = false;
    std::uint16_t highest = 0;
    std::uint64_t first_at = 0;
    std::uint64_t last_packet_at = 0;
    std::uint64_t stalled_since = 0;   // when a loss was first seen, 0 = none
    std::uint64_t first_request_at = 0;
    std::uint64_t requested_at = 0;
    int requests = 0;
    bool resent_arrived = false;
    // repair packets: their header (fec_count 0 until one came), which of them came, and their bytes
    std::uint16_t fec_count = 0;
    std::uint16_t fec_packets = 0;
    std::uint32_t fec_bytes = 0;
    std::uint8_t fec_flags = 0;
    std::array<std::uint8_t, stream_fec_t::max_parity> parity_got {};
    std::vector<std::uint8_t> parity;   // fec_count x 1 KB
    bool rebuilt = false;
    bool timed = false;
    std::uint64_t sender_ns = 0;
    std::uint64_t complete_at = 0;      // when it was first seen whole, 0 = not yet

    void clear() {
      if (used) {
        std::fill(got.begin(), got.end(), 0);
        if (first_request_at) {
          std::fill(asked.begin(), asked.end(), 0);
        }
      }
      if (fec_count) {
        parity_got.fill(0);
      }
      fec_count = 0;
      fec_packets = 0;
      fec_bytes = 0;
      fec_flags = 0;
      rebuilt = false;
      timed = false;
      sender_ns = 0;
      complete_at = 0;
      used = false;
      received = 0;
      count = -1;
      bytes = 0;
      keyframe = false;
      highest = 0;
      first_at = last_packet_at = stalled_since = first_request_at = requested_at = 0;
      requests = 0;
      resent_arrived = false;
    }
    bool complete() const { return count > 0 && received == (std::uint32_t)count && bytes != 0; }
  };

  static constexpr std::uint64_t hole_delay_ns = 2'000'000ull;
  static constexpr std::uint64_t more_delay_ns = 6'000'000ull;
  // a frame whose packets stopped coming, with its count known and no newer frame yet: its tail is late or lost
  static constexpr std::uint64_t quiet_ns = 12'000'000ull;
  static constexpr int max_requests = 5;

  std::array<slot_t, slot_count> slots;
  bool started = false;
  bool stream_new = true;     // no whole frame of this stream was handed on yet
  bool loss_pending = true;   // the first frame after a start counts as after a loss: it needs a keyframe
  std::uint16_t next = 0;     // the frame handed on next
  std::uint16_t newest = 0;   // the newest frame a packet came for
  std::uint64_t rtt_ns = 50'000'000ull;
  std::vector<std::uint16_t> missing;
  // The sharer stamps its frames in the repair packets, which go right after a frame's own: a whole frame waits a
  // moment for the first of them, so it is handed on with its time. Only once the stream has shown it stamps
  std::uint64_t clock_now = 0;
  std::uint64_t handed_at = 0;   // when the last frame was handed on
  bool timed_stream = false;
  static constexpr std::uint64_t stamp_wait_ns = 4'000'000ull;

  static std::uint16_t distance(std::uint16_t from, std::uint16_t to) { return (to - from) & sequence_mask; }

  // How long resends usually take, from the first request on. The ping doesn't tell: it is measured now and then and a
  // full line makes a trip ten times that, and a packet lost before the server comes from the sharer, a round trip
  // more that is not known here. Not the slowest: one whose resend was lost too would make all ask later
  std::uint64_t resend_ns = 0;
  void learn_resend(std::uint64_t took) {
    std::int64_t off = (std::int64_t)std::min<std::uint64_t>(took, 300'000'000ull) - (std::int64_t)resend_ns;
    resend_ns += off / 4;
  }

  // asked again after a round trip. Given up on after some of them, but not before min_wait: a picture that stands
  // for a tenth of a second is seen less than the wait for a keyframe after a dropped frame
  static constexpr std::uint64_t min_wait_ns = 120'000'000ull;
  std::uint64_t trip_ns() const { return std::max(rtt_ns, resend_ns); }
  std::uint64_t retry_ns() const { return std::clamp<std::uint64_t>(trip_ns() + trip_ns() / 4, 8'000'000ull, 100'000'000ull); }
  std::uint64_t give_up_ns() const {
    return std::clamp<std::uint64_t>(trip_ns() * 5 / 2 + 15'000'000ull, min_wait_ns, 300'000'000ull) + extra_ns;
  }

  // when each recent frame was given up on, to see how late its resends came after that
  std::array<std::uint64_t, slot_count> dropped_at {};
  std::array<std::uint16_t, slot_count> dropped_sequence {};
  // added to the give up time: resends can come much later than the ping says (a full upload, a busy computer), and
  // a frame given up on a moment before its resend arrives costs a wait for a keyframe, often a second
  std::uint64_t extra_ns = 0;
  std::uint64_t extra_since = 0;
  static constexpr std::uint64_t max_extra_ns = 250'000'000ull;

  void learn_lateness(std::uint16_t sequence, std::uint64_t now) {
    std::size_t i = sequence % slot_count;
    if (dropped_sequence[i] != sequence || dropped_at[i] == 0) {
      return;
    }
    std::uint64_t late_by = now - dropped_at[i];
    dropped_at[i] = 0;
    if (late_by > max_extra_ns) {
      return;
    }
    std::uint64_t want = std::min<std::uint64_t>(extra_ns + late_by + 10'000'000ull, max_extra_ns);
    if (want > extra_ns) {
      extra_ns = want;
    }
    extra_since = now;
  }

  slot_t& slot_for(std::uint16_t sequence, std::uint64_t now) {
    slot_t& slot = slots[sequence % slot_count];
    if (!slot.used || slot.sequence != sequence) {
      slot.clear();
      slot.used = true;
      slot.sequence = sequence;
      slot.first_at = now;
      slot.last_packet_at = now;
    }
    return slot;
  }

  void collect_missing(const slot_t& slot, bool newer_exists, std::uint64_t now) {
    if (slot.complete()) {
      return;
    }
    if (slot.received == 0) {
      // nothing of it came: its first packet says how big it is
      if (newer_exists) {
        missing.push_back(0);
      }
      return;
    }
    // a repair packet goes after all of the frame's own: one came, the frame's tail was sent too
    bool tail_lost = newer_exists || now - slot.last_packet_at >= quiet_ns || slot.fec_count != 0;
    std::uint32_t end = slot.highest;
    if (slot.count > 0 && tail_lost) {
      end = (std::uint32_t)slot.count - 1;
    }
    for (std::uint32_t i = 0; i <= end && i < max_packets; ++i) {
      if (!slot.got[i] && (i < slot.highest || tail_lost)) {
        missing.push_back((std::uint16_t)i);
      }
    }
    // the count isn't known (no head, no short packet) and the frame is over: the head gives it
    if (missing.empty() && slot.count < 0 && tail_lost && !slot.got[0]) {
      missing.push_back(0);
    }
  }

  void on_parity(std::uint16_t sequence, const packet_t& p, std::uint64_t now) {
    if (p.size < sizeof(stream_fec_t::header_t) + packet_bytes) {
      return;
    }
    stream_fec_t::header_t h;
    std::memcpy(&h, p.data, sizeof(h));
    std::uint64_t stamp = 0;
    bool stamped = (h.flags & stream_fec_t::flag_timestamp) && p.size >= sizeof(h) + packet_bytes + sizeof(stamp);
    if (stamped) {
      std::memcpy(&stamp, p.data + sizeof(h) + packet_bytes, sizeof(stamp));
    }
    if (h.magic != stream_fec_t::magic || h.parity_count == 0 || h.parity_count > stream_fec_t::max_parity ||
      h.packet_count == 0 || h.packet_count > max_packets || p.index < h.packet_count ||
      p.index - h.packet_count >= h.parity_count ||
      h.frame_bytes <= (std::uint32_t)(h.packet_count - 1) * packet_bytes || h.frame_bytes > (std::uint32_t)h.packet_count * packet_bytes) {
      return;
    }
    slot_t& slot = slot_for(sequence, now);
    // the frame's own packets say otherwise: not this frame's (a restart), left alone
    if ((slot.count > 0 && slot.count != h.packet_count) || (slot.fec_count && slot.fec_count != h.parity_count)) {
      return;
    }
    std::uint16_t group = p.index - h.packet_count;
    ++stats.repair_packets;
    if (stamped) {
      ++stats.stamped_repairs;
      timed_stream = true;
      slot.timed = true;
      slot.sender_ns = stamp;
    }
    if (!slot.fec_count) {
      slot.fec_count = h.parity_count;
      slot.fec_packets = h.packet_count;
      slot.fec_bytes = h.frame_bytes;
      slot.fec_flags = h.flags;
      if (slot.parity.size() < (std::size_t)h.parity_count * packet_bytes) {
        slot.parity.resize((std::size_t)h.parity_count * packet_bytes);
      }
      // what the head and the last packet would say, they may be the lost ones
      slot.count = h.packet_count;
      slot.bytes = h.frame_bytes;
      if (!slot.got[0]) {
        slot.keyframe = (h.flags & stream_fec_t::flag_keyframe) != 0;
      }
    }
    if (!slot.parity_got[group]) {
      std::memcpy(slot.parity.data() + (std::size_t)group * packet_bytes, p.data + sizeof(h), packet_bytes);
      slot.parity_got[group] = 1;
    }
    slot.last_packet_at = now;
    repair(slot);
    deliver();
    poll(now);
  }

  // every group missing exactly one packet whose repair packet is here: that packet rebuilt
  void repair(slot_t& slot) {
    if (!slot.fec_count || slot.complete()) {
      return;
    }
    std::uint32_t n = slot.fec_packets, groups = slot.fec_count;
    if (slot.data.size() < (std::size_t)n * packet_bytes) {
      slot.data.resize((std::size_t)n * packet_bytes);
    }
    for (std::uint32_t g = 0; g < groups && g < n; ++g) {
      if (!slot.parity_got[g]) {
        continue;
      }
      std::int64_t lost = -1;
      for (std::uint32_t i = g; i < n; i += groups) {
        if (!slot.got[i]) {
          if (lost >= 0) {
            lost = -2;
            break;
          }
          lost = i;
        }
      }
      if (lost < 0) {
        continue;
      }
      std::array<std::uint8_t, packet_bytes> out;
      std::memcpy(out.data(), slot.parity.data() + (std::size_t)g * packet_bytes, packet_bytes);
      for (std::uint32_t i = g; i < n; i += groups) {
        if ((std::int64_t)i == lost) {
          continue;
        }
        const std::uint8_t* in = slot.data.data() + (std::size_t)i * packet_bytes;
        std::size_t length = stream_fec_t::packet_length(i, n, slot.fec_bytes);
        for (std::size_t b = 0; b < length; ++b) {
          out[b] ^= in[b];
        }
      }
      std::size_t length = stream_fec_t::packet_length((std::uint32_t)lost, n, slot.fec_bytes);
      std::memcpy(slot.data.data() + (std::size_t)lost * packet_bytes, out.data(), length);
      slot.got[(std::size_t)lost] = 1;
      ++slot.received;
      ++stats.rebuilt;
      slot.rebuilt = true;
      slot.highest = std::max<std::uint16_t>(slot.highest, (std::uint16_t)lost);
    }
  }

  void deliver() {
    while (started) {
      slot_t& slot = slots[next % slot_count];
      if (!slot.used || slot.sequence != next || !slot.complete()) {
        return;
      }
      if (!slot.complete_at) {
        slot.complete_at = clock_now ? clock_now : 1;
      }
      if (timed_stream && !slot.timed && clock_now - slot.complete_at < stamp_wait_ns) {
        return;
      }
      ++stats.frames;
      handed_at = clock_now;
      if (slot.timed) {
        ++stats.timed_frames;
      }
      else if (timed_stream) {
        ++stats.unstamped_frames;
      }
      bool recovered = slot.resent_arrived;
      if (recovered) {
        ++stats.recovered;
      }
      else if (slot.rebuilt) {
        ++stats.rebuilt_frames;
      }
      if (on_frame) {
        on_frame(frame_t{next, slot.data.data(), slot.bytes, slot.keyframe, loss_pending, recovered, slot.timed, slot.sender_ns, stream_new});
      }
      loss_pending = false;
      stream_new = false;
      slot.clear();
      next = (next + 1) & sequence_mask;
    }
  }

  void drop_next(std::uint64_t now) {
    slot_t& slot = slots[next % slot_count];
    ++stats.dropped;
    if (slot.used && slot.sequence == next) {
      if (!slot.got[0]) {
        ++stats.dropped_head;
      }
      std::uint32_t expected = slot.count > 0 ? (std::uint32_t)slot.count : (std::uint32_t)slot.highest + 1;
      stats.dropped_packets += expected > slot.received ? expected - slot.received : 0;
    }
    else {
      ++stats.dropped_head;
    }
    slot.clear();
    loss_pending = true;
    dropped_at[next % slot_count] = now;
    dropped_sequence[next % slot_count] = next;
    next = (next + 1) & sequence_mask;
    deliver();
  }
};

// When to show a frame the sharer stamped: at its time on the sharer's clock plus the usual delay to here plus a
// margin for the jitter, so frames that left evenly spaced are shown evenly spaced even when the network bunches
// them. The two clocks differ by an unknown constant, it is part of the delay. The delay is the shortest of the last
// two seconds (a frame that took the fastest way), the margin covers 95 of 100 frames; the rest are shown when they
// come. The margin grows at once and shrinks slowly, a sudden shorter delay would show two frames at once.
struct playout_t {
  // about 8 s at 60 fps. The delays were taken over 2 s and frames held for the 95th of 100: 5 frames in 100 came
  // too late by design, a stutter every 2 s, more with much motion (big frames, slower on the way). Now all but the
  // slowest 1 in 200 of the last 8 s are waited for
  static constexpr std::size_t window = 512;
  static constexpr std::int64_t max_margin_ns = 120'000'000;
  static constexpr std::uint64_t calm_ns = 60'000'000'000ull;

  void reset() {
    count = 0;
    at = 0;
    have = again = false;
    last_due = jumped_at = 0;
  }

  // arrival on this clock, sender_ns on the sharer's: when to show it, on this clock
  std::uint64_t due(std::uint64_t sender_ns, std::uint64_t arrival) {
    std::int64_t delay = (std::int64_t)(arrival - sender_ns);
    // another sharer or a restarted one: its clock has nothing to do with the last one's
    if (have && (delay - last_delay > 1'000'000'000 || last_delay - delay > 1'000'000'000)) {
      reset();
    }
    last_delay = delay;
    delays[at++ % window] = delay;
    count = std::min(count + 1, window);
    if (!have || count < 16 || arrival - updated_at > 250'000'000ull) {
      std::array<std::int64_t, window> sorted;
      std::copy(delays.begin(), delays.begin() + count, sorted.begin());
      std::sort(sorted.begin(), sorted.begin() + count);
      std::int64_t fastest = sorted[0];
      std::int64_t want = std::clamp<std::int64_t>(sorted[count * 995 / 1000] - fastest + 2'000'000, 0, max_margin_ns);
      if (!have) {
        base = fastest;
        margin = want;
        have = true;
      }
      else {
        // a quarter ms each 250 ms: 1 ms a second, a frame shown 1/16 ms early each frame isn't seen. The margin comes
        // down four times slower while such waits come again: motion comes and goes, the next burst of big frames
        // shouldn't find it gone. After a single one in calm_ns it goes within seconds, at most 10 ms a second (a frame
        // 1/6 ms early): one stall of 130 ms kept the picture 115 ms behind for minutes
        std::int64_t step = 250'000;
        if (want > margin + 20'000'000) {
          if (arrival - jumped_at > 10'000'000'000ull) {
            again = jumped_at && arrival - jumped_at < calm_ns;
          }
          jumped_at = arrival;
        }
        else if (again && arrival - jumped_at > calm_ns) {
          again = false;
        }
        std::int64_t down = again ? step / 4 : std::clamp<std::int64_t>((margin - want) / 16, step / 4, step * 10);
        base = fastest < base ? std::max(fastest, base - step) : std::min(fastest, base + step);
        margin = want > margin ? want : std::max(want, margin - down);
      }
      updated_at = arrival;
    }
    std::uint64_t when = sender_ns + (std::uint64_t)(base + margin);
    // in order, never before the one before it
    if (when < last_due) {
      when = last_due;
    }
    last_due = when;
    return when;
  }

  // when a frame of that time would have come the fastest way, on this clock
  std::uint64_t fastest(std::uint64_t sender_ns) const { return sender_ns + (std::uint64_t)base; }

  // how far behind the sharer the picture is held beyond the fastest delay, for the log
  double margin_ms() const { return have ? margin / 1e6 : 0.0; }

private:
  std::array<std::int64_t, window> delays {};
  std::size_t count = 0, at = 0;
  bool have = false;
  std::int64_t base = 0, margin = 0, last_delay = 0;
  std::uint64_t updated_at = 0, last_due = 0;
  std::uint64_t jumped_at = 0; // the margin last grew by much
  bool again = false;          // and not long after the time before
};
