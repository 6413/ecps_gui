// Short, soft notification sounds: a chat message from someone else, someone joining the channel, someone leaving,
// a stream starting or stopping, the server connection lost, something that waits for you (a file offer).
// Made here from sine notes (soft attack, slow fade, a touch of the octave above) instead of shipped as files.
// The network thread only marks a sound as wanted (request), the gui thread plays it (tick), so the audio
// system is used from one thread. Several of one kind within a short time play once
#include "notify_sounds_shared.h"

struct notify_sounds_t {
  enum kind_e : std::uint32_t { message, join, leave, stream_start, stream_stop, disconnect, notification, kind_count };

  // any thread
  void request(kind_e kind) {
    pending.fetch_or(1u << kind, std::memory_order_relaxed);
  }

  // gui thread, every frame. volume 0 is off, 1 the normal level
  void tick(f32_t volume) {
    std::uint32_t wanted = pending.exchange(0, std::memory_order_relaxed);
    if (!wanted || volume <= 0.f) {
      return;
    }
    if (volume != built_volume) {
      build(volume);
    }
    auto now = std::chrono::steady_clock::now();
    for (std::uint32_t k = 0; k < kind_count; ++k) {
      if (!(wanted & (1u << k)) || now - last_played[k] < std::chrono::milliseconds(400)) {
        continue;
      }
      last_played[k] = now;
      (void)ecps_expected_sync([&] {
        // one push plays the whole short clip once, then the player falls silent
        players[k].push(pcm[k].data(), (std::uint32_t)(pcm[k].size() / 2));
      });
    }
  }

private:
  void build(f32_t volume) {
    for (std::uint32_t k = 0; k < kind_count; ++k) {
      pcm[k] = ecps_notify_sound::pcm((ecps_notify_sound::kind_e)k, volume);
    }
    for (std::uint32_t k = 0; k < kind_count; ++k) {
      if (!started[k]) {
        started[k] = players[k].start();
      }
      players[k].set_volume(1.f); // the requested volume is baked into the samples already
    }
    built_volume = volume;
  }

  std::atomic<std::uint32_t> pending{0};
  f32_t built_volume = -1.f;
  std::vector<f32_t> pcm[kind_count];
  // live_player_t is in fan.audio_stream, which is also built when the Nix package disables FAN_AUDIO
  fan::audio::live_player_t players[kind_count];
  bool started[kind_count] = {};
  std::chrono::steady_clock::time_point last_played[kind_count]{};
};

inline notify_sounds_t notify_sounds;
