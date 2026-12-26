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
    if ((kind == join || kind == leave || kind == stream_start || kind == stream_stop) &&
      std::chrono::steady_clock::now().time_since_epoch().count() < people_quiet_until.load(std::memory_order_relaxed)) {
      return;
    }
    pending.fetch_or(1u << kind, std::memory_order_relaxed);
  }

  // no sounds about people and their streams for this long, any thread
  void quiet_people(std::chrono::steady_clock::duration time) {
    people_quiet_until.store((std::chrono::steady_clock::now() + time).time_since_epoch().count(), std::memory_order_relaxed);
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
    // the sounds wanted now are mixed into one clip: one audio output for all of them, not one each
    mixed.clear();
    for (std::uint32_t k = 0; k < kind_count; ++k) {
      if (!(wanted & (1u << k)) || now - last_played[k] < std::chrono::milliseconds(400)) {
        continue;
      }
      last_played[k] = now;
      if (mixed.size() < pcm[k].size()) {
        mixed.resize(pcm[k].size(), 0.f);
      }
      for (std::size_t i = 0; i < pcm[k].size(); ++i) {
        mixed[i] += pcm[k][i];
      }
    }
    if (mixed.empty() || !started) {
      return;
    }
    for (f32_t& sample : mixed) {
      sample = std::clamp(sample, -1.f, 1.f);
    }
    (void)ecps_expected_sync([&] {
      // one push plays the clip once, then the player falls silent
      player.push(mixed.data(), (std::uint32_t)(mixed.size() / 2));
    });
  }

private:
  void build(f32_t volume) {
    for (std::uint32_t k = 0; k < kind_count; ++k) {
      pcm[k] = ecps_notify_sound::pcm((ecps_notify_sound::kind_e)k, volume);
    }
    if (!started) {
      started = player.start();
    }
    player.set_volume(1.f); // the requested volume is baked into the samples already
    built_volume = volume;
  }

  std::atomic<std::uint32_t> pending{0};
  std::atomic<std::chrono::steady_clock::rep> people_quiet_until{0};
  f32_t built_volume = -1.f;
  std::vector<f32_t> pcm[kind_count];
  // live_player_t is in fan.audio_stream, which is also built when the Nix package disables FAN_AUDIO
  fan::audio::live_player_t player;
  bool started = false;
  std::vector<f32_t> mixed;
  std::chrono::steady_clock::time_point last_played[kind_count]{};
};

inline notify_sounds_t notify_sounds;
