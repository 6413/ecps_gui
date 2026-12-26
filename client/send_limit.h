#pragma once
// Keeps the shared stream at the chosen bitrate when the encoder can't. A picture of nothing but fine detail (noise,
// rain, leaves) stays big even at the strongest compression there is: NVENC gave 51 Mb/s of the 12 asked for, viewers
// lost packets, and lowering the bitrate changed nothing. What goes out is counted here. While it is more than the
// bitrate allows, frames are left out before they are encoded: nothing refers to them, the viewer sees fewer frames
struct send_limit_t {
  // this much may go out ahead: a keyframe is several frames' worth, and the encoder keeps to an eighth of a second
  static constexpr double burst_seconds = 0.35;
  // the encoder is a percent or two over the bitrate by itself: no reason to leave a frame out now and then
  static constexpr double slack = 1.02;
  // The bitrate somebody picks is all that goes out: the video, a tenth more of repair packets (stream_fec_t) and the
  // packets' headers. The encoder gets what is left for the video
  static constexpr double overhead = 1.14;

  double ahead_bits = 0;   // sent and not yet covered by the bitrate
  std::uint64_t at = 0;    // ns
  std::uint32_t kept = 0, left_out = 0;

  void reset() {
    *this = {};
  }
  // before each frame, bits a second for the video and ns. False: leave this frame out
  bool allows(double bitrate, std::uint64_t now) {
    if (at && now > at) {
      ahead_bits = std::max(0.0, ahead_bits - bitrate * slack * ((now - at) / 1e9));
    }
    at = now;
    bool ok = ahead_bits <= bitrate * burst_seconds;
    ++(ok ? kept : left_out);
    return ok;
  }
  void sent(std::uint64_t bytes) {
    ahead_bits += bytes * 8.0;
  }
};
