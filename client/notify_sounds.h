// Short, soft notification sounds: a chat message from someone else, someone joining the channel, someone leaving,
// a stream starting or stopping, the server connection lost, something that waits for you (a file offer).
// Made here from sine notes (soft attack, slow fade, a touch of the octave above) instead of shipped as files.
// The network thread only marks a sound as wanted (request), the gui thread plays it (tick), so the audio
// system is used from one thread. Several of one kind within a short time play once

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
  static constexpr std::uint32_t sample_rate = 48000;

  struct note_t {
    f32_t frequency;
    f32_t start;    // seconds
    f32_t loudness;
  };

  // stereo float32
  static std::vector<f32_t> render(std::initializer_list<note_t> notes, f32_t volume) {
    constexpr f32_t attack = 0.025f;  // a soft swell, not a tap
    constexpr f32_t fade = 0.2f;      // time constant of the fade out
    constexpr f32_t length = 0.8f;    // each note, by then it's quiet
    f32_t end = 0.f;
    for (auto& n : notes) {
      end = std::max(end, n.start + length);
    }
    std::size_t frames = (std::size_t)(end * sample_rate);
    std::vector<f32_t> pcm(frames * 2, 0.f);
    for (auto& n : notes) {
      std::size_t first = (std::size_t)(n.start * sample_rate);
      for (std::size_t i = first; i < frames; ++i) {
        f32_t t = (f32_t)(i - first) / sample_rate;
        if (t > length) {
          break;
        }
        f32_t envelope = std::min(t / attack, 1.f) * std::exp(-t / fade);
        // the last 20 ms go to zero, no click at the end
        envelope *= std::min((length - t) / 0.02f, 1.f);
        f32_t phase = 2.f * 3.14159265f * n.frequency * t;
        f32_t s = (std::sin(phase) + 0.04f * std::sin(2.f * phase)) * envelope * n.loudness;
        pcm[i * 2] += s;
        pcm[i * 2 + 1] += s;
      }
    }
    // the notes overlap: scale the whole clip to one quiet peak, so it never gets near full scale and breaks up
    f32_t peak = 0.f;
    for (auto s : pcm) {
      peak = std::max(peak, std::abs(s));
    }
    f32_t scale = peak > 0.f ? 0.1f * std::min(volume, 2.f) / peak : 0.f;
    for (auto& s : pcm) {
      s *= scale;
    }
    return pcm;
  }

  void build(f32_t volume) {
    // low and calm notes. G4 then C5, quieter than the others: it's the one heard most
    pcm[message] = render({{392.f, 0.f, 0.15f}, {523.25f, 0.11f, 0.13f}}, volume);
    // D4 up to A4 for a join, down for a leave: like the stream sounds, a little higher
    pcm[join] = render({{293.66f, 0.f, 0.2f}, {440.f, 0.16f, 0.17f}}, volume);
    pcm[leave] = render({{440.f, 0.f, 0.17f}, {293.66f, 0.16f, 0.2f}}, volume);
    // A3 up to E4 when a stream starts, down when it stops
    pcm[stream_start] = render({{220.f, 0.f, 0.2f}, {329.63f, 0.16f, 0.17f}}, volume);
    pcm[stream_stop] = render({{329.63f, 0.f, 0.17f}, {220.f, 0.16f, 0.2f}}, volume);
    // connection lost: E4 C4 A3 slowly down
    pcm[disconnect] = render({{329.63f, 0.f, 0.17f}, {261.63f, 0.18f, 0.18f}, {220.f, 0.36f, 0.2f}}, volume);
    // something waits for you: the same note twice, E4
    pcm[notification] = render({{329.63f, 0.f, 0.18f}, {329.63f, 0.22f, 0.16f}}, volume);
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
