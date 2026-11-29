// The notes of the notification sounds, shared by the desktop client and the web gui. Only the samples are made
// here: each side plays them its own way. A note fades in softly and out over a long tail, and the whole clip is
// scaled to one quiet peak so it never gets near full scale.
#pragma once

#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <vector>

namespace ecps_notify_sound {

struct note_t {
  float frequency;
  float start;    // seconds
  float loudness;
};

inline std::vector<float> render(std::initializer_list<note_t> notes, float volume) {
  constexpr float attack = 0.025f;  // a soft swell, not a tap
  constexpr float fade = 0.2f;      // time constant of the fade out
  constexpr float length = 0.8f;    // each note, by then it's quiet
  constexpr float sample_rate = 48000.f;
  float end = 0.f;
  for (auto& note : notes) {
    end = std::max(end, note.start + length);
  }
  std::size_t frames = (std::size_t)(end * sample_rate);
  std::vector<float> pcm(frames * 2, 0.f);
  for (auto& note : notes) {
    std::size_t first = (std::size_t)(note.start * sample_rate);
    for (std::size_t i = first; i < frames; ++i) {
      float t = (float)(i - first) / sample_rate;
      if (t > length) {
        break;
      }
      float envelope = std::min(t / attack, 1.f) * std::exp(-t / fade);
      // the last 20 ms go to zero, no click at the end
      envelope *= std::min((length - t) / 0.02f, 1.f);
      float phase = 2.f * 3.14159265f * note.frequency * t;
      float s = (std::sin(phase) + 0.04f * std::sin(2.f * phase)) * envelope * note.loudness;
      pcm[i * 2] += s;
      pcm[i * 2 + 1] += s;
    }
  }
  float peak = 0.f;
  for (float s : pcm) {
    peak = std::max(peak, std::abs(s));
  }
  float scale = peak > 0.f ? 0.1f * std::min(volume, 2.f) / peak : 0.f;
  for (float& s : pcm) {
    s *= scale;
  }
  return pcm;
}

enum kind_e : unsigned { message, join, leave, stream_start, stream_stop, disconnect, notification, kind_count };

// stereo, interleaved, 48 kHz
inline std::vector<float> pcm(kind_e kind, float volume) {
  switch (kind) {
    // low and calm notes. G4 then C5, quieter than the others: it's the one heard most
    case message: return render({{392.f, 0.f, 0.15f}, {523.25f, 0.11f, 0.13f}}, volume);
    // D4 up to A4 for a join, down for a leave: like the stream sounds, a little higher
    case join: return render({{293.66f, 0.f, 0.2f}, {440.f, 0.16f, 0.17f}}, volume);
    case leave: return render({{440.f, 0.f, 0.17f}, {293.66f, 0.16f, 0.2f}}, volume);
    // A3 up to E4 when a stream starts, down when it stops
    case stream_start: return render({{220.f, 0.f, 0.2f}, {329.63f, 0.16f, 0.17f}}, volume);
    case stream_stop: return render({{329.63f, 0.f, 0.17f}, {220.f, 0.16f, 0.2f}}, volume);
    // connection lost: E4 C4 A3 slowly down
    case disconnect: return render({{329.63f, 0.f, 0.17f}, {261.63f, 0.18f, 0.18f}, {220.f, 0.36f, 0.2f}}, volume);
    // something waits for you: the same note twice, E4
    case notification: return render({{329.63f, 0.f, 0.18f}, {329.63f, 0.22f, 0.16f}}, volume);
    default: return {};
  }
}

} // namespace ecps_notify_sound
