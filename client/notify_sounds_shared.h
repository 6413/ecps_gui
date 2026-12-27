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

std::vector<float> render(std::initializer_list<note_t> notes, float volume);

enum kind_e : unsigned { message, join, leave, stream_start, stream_stop, disconnect, notification, kind_count };

// stereo, interleaved, 48 kHz
std::vector<float> pcm(kind_e kind, float volume);

} // namespace ecps_notify_sound
