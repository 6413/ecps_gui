#pragma once

// How long someone who controls a computer waits for what they did to show on their screen, written to the log of the
// controlled computer (lines with "delay:").
//  - the viewer sends a probe twice a second, the way its mouse and keys go. The sharer answers with its clock
//  - the first picture made after that time, once it is on the viewer's window, ends the measurement. Only the viewer's
//    clock is subtracted, the two need not agree
//  - the next probe takes the result to the sharer
// What the game itself needs to react and the viewer's screen to show it are not in it. The messages are
// Channel_Log_Data with a stream of their own: any server passes them on and older clients leave them alone

#include <array>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <string>
#include <unordered_map>

struct delay_meter_t {
  using C2S = ecps_backend_t::Protocol_C2S_t;
  using S2C = ecps_backend_t::Protocol_S2C_t;
  using sid_t = ecps_backend_t::Protocol_SessionID_t;
  using cid_t = ecps_backend_t::Protocol_ChannelID_t;

  static constexpr std::uint8_t stream = 3; // 1 and 2 are stdout and stderr
  enum kind_e : std::uint32_t { probe = 1, answer = 2 };

  struct message_t {
    std::uint64_t host_ns = 0;  // answer: a picture made from here on can show what the probe did
    std::uint32_t id = 0;
    std::uint32_t kind = 0;
    // probe: how the one before it went. -1: there was none, 0: no picture came in time
    float total_ms = -1.f;
    float trip_ms = 0.f;        // to the sharer and back, without a picture
    float shown_fps = 0.f;
    float ping_ms = 0.f;        // the viewer's to the server
  };

  static C2S::Channel_Log_Data_t pack(cid_t channel, sid_t peer, const message_t& message);

  // ---- the viewer

  void frame_came(std::uint64_t came, std::uint64_t made_ns);        // came: what latest_frame_t::take gives back
  void frame_shown(std::uint64_t came, std::uint64_t now_ns);
  void on_answer(const message_t& message);
  // gui thread, each frame. True: out is to be sent
  bool next_probe(bool controlling, float shown_fps, float ping_ms, std::uint64_t now_ns, message_t& out);

  // ---- the sharer, network thread

  message_t on_probe(std::uint32_t peer, const std::string& name, const message_t& message);

private:
  static constexpr std::uint64_t interval_ns = 500'000'000ull, give_up_ns = 2'000'000'000ull;

  void finish(); // with the mutex held

  std::mutex mutex;
  struct frame_t { std::uint64_t came = 0, made_ns = 0, shown_ns = 0; };
  std::array<frame_t, 256> frames {};
  std::size_t frame_at = 0;
  std::uint32_t id = 0;
  std::uint64_t sent_ns = 0, host_ns = 0;
  bool open = false;
  float total_ms = -1.f, trip_ms = 0.f;

  struct seen_t {
    std::uint64_t printed_ns = 0;
    int count = 0, missed = 0;
    float total = 0.f, best = 0.f, worst = 0.f, trip = 0.f;
  };
  std::unordered_map<std::uint32_t, seen_t> seen;
};
