// Voice chat implementation, out of line.
#include "gui_std.h" // precompiled, first
#define ECPS_CORE_ONLY
#include "app_state.h"
#include "voice_packet.h"

void voice_chat_t::join(channel_id_t channel_id) {
    wanted_channel.store(channel_id.i);
    capture_failed = false;
  }

void voice_chat_t::leave() {
    wanted_channel.store(-1);
  }

bool voice_chat_t::is_wanted(channel_id_t channel_id) const {
    return wanted_channel.load() == (int)channel_id.i;
  }

bool voice_chat_t::is_active() const {
    return active_channel.load() != -1;
  }

void voice_chat_t::update(const settings_t& settings) {
    int wanted = wanted_channel.load();
    if (wanted != -1 && !ecps_backend.is_channel_joined(channel_id_t((uint16_t)wanted))) {
      leave();
    }
    bool want_capture = is_active() && !muted.load();
    if (settings.device != device) {
      capture_failed = false;
    }
    if (capture.is_running() && (!want_capture || settings.device != device)) {
      capture.stop();
    }
    device = settings.device;
    capture.set_gain(settings.gain);
    threshold.store(settings.threshold, std::memory_order_relaxed);
    push_to_talk.store(settings.push_to_talk, std::memory_order_relaxed);
    bitrate.store(settings.bitrate, std::memory_order_relaxed);
    if (want_capture && !capture.is_running() && !capture_failed) {
      bool opened = encoder.open(settings.bitrate, true);
      encoder_bitrate = settings.bitrate;
      // each packet carries whole copies of the ones before it, better than what the FEC could rebuild
      encoder.set_fec(false);
      expected_loss = -1; // a new encoder, it is told again
      capture_failed = !opened ||
        !capture.start([this](const f32_t* pcm, std::uint32_t) { encode(pcm); }, device);
      if (capture_failed) {
        fan::print("voice chat:", capture.get_error().empty() ? std::string("the encoder failed to start") : capture.get_error());
      }
    }

    if (!capture.is_running()) {
      level.store(0.f, std::memory_order_relaxed);
    }
    echo_cancel.store(settings.echo_cancel, std::memory_order_relaxed);
    noise_suppress.store(settings.noise_suppress, std::memory_order_relaxed);
    normalize.store(settings.normalize, std::memory_order_relaxed);

    bool listening = is_active() && !deafened.load();
    if (mixer_opening.valid()) {
      if (mixer_opening.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        mixer_open = mixer_opening.get();
        mixer_failed = !mixer_open;
        if (mixer_failed) {
          fan::print("voice chat: playback failed to start");
        }
      }
    }
    else if (mixer_open && (!listening || settings.output_device != output_device)) {
      mixer.stop();
      mixer_open = false;
    }
    else if (listening && !mixer_open && (!mixer_failed || settings.output_device != output_device)) {
      output_device = settings.output_device;
      mixer.played = [this](const f32_t* pcm, std::uint32_t frame_count) {
        if (echo_cancel.load(std::memory_order_relaxed)) {
          echo.push_reference(pcm, frame_count);
        }
      };
      mixer_opening = std::async(std::launch::async, [this] { return mixer.start(output_device); });
    }
    mixer_failed = mixer_failed && listening;
    mixer.set_volume(settings.volume);

    std::lock_guard<std::mutex> lock(speakers_mutex);
    auto members = listening ? ecps_backend.voice_members_of(channel_id_t((uint16_t)active_channel.load())) : std::vector<std::uint32_t>();
    std::erase_if(speakers, [&](const auto& speaker) {
      bool gone = std::find(members.begin(), members.end(), speaker.first) == members.end();
      if (gone) {
        mixer.remove(speaker.first);
      }
      return gone;
    });
    for (auto it = speaker_volumes.begin(); it != speaker_volumes.end();) {
      if (std::find(members.begin(), members.end(), it->first) == members.end()) {
        it = speaker_volumes.erase(it);
      }
      else {
        ++it;
      }
    }
  }

bool voice_chat_t::has_work() const {
    return active_channel.load() != -1 || wanted_channel.load() != -1 ||
      std::chrono::steady_clock::now() - ecps_backend.voice_probed_at >= std::chrono::seconds(2);
  }

void voice_chat_t::encode(const f32_t* input) {
    voice_frame_t pcm;
    std::copy(input, input + pcm.size(), pcm.begin());
    bool cancel = echo_cancel.load(std::memory_order_relaxed);
    if (cancel && !echo_running) {
      echo.reset();
    }
    echo_running = cancel;
    if (cancel) {
      echo.process(pcm.data(), fan::audio::stream_frame_size);
    }
    bool suppress = noise_suppress.load(std::memory_order_relaxed);
    if (suppress && !noise_running) {
      noise.reset();
    }
    noise_running = suppress;
    if (suppress) {
      noise.process(pcm.data(), fan::audio::stream_frame_size);
    }
    f32_t peak = 0.f;
    for (f32_t sample : pcm) {
      peak = std::max(peak, std::abs(sample));
    }
    level.store(peak, std::memory_order_relaxed);
    std::int64_t now = now_ms();
    if (push_to_talk.load(std::memory_order_relaxed)) {
      if (!talk_key_down.load(std::memory_order_relaxed)) {
        loud_at_ms.store(0, std::memory_order_relaxed);
        for (auto& b : before) {
          b.at_ms = 0;
        }
        sending = false;
        return;
      }
      loud_at_ms.store(now, std::memory_order_relaxed);
    }
    else if (peak >= threshold.load(std::memory_order_relaxed)) {
      loud_at_ms.store(now, std::memory_order_relaxed);
    }
    if (now - loud_at_ms.load(std::memory_order_relaxed) > hold_ms) {
      sending = false;
      std::swap(before[0], before[1]);
      before[1].pcm = pcm;
      before[1].at_ms = now;
      return;
    }
    if (!sending) {
      for (auto& b : before) {
        // older ones are from before the microphone was closed for a while
        if (b.at_ms && now - b.at_ms < 100) {
          send_frame(b.pcm.data(), now);
        }
        b.at_ms = 0;
      }
    }
    sending = true;
    send_frame(pcm.data(), now);
  }

void voice_chat_t::send_frame(const f32_t* pcm, std::int64_t now) {
    // the listeners' reports set how many earlier packets each one carries copies of, and how much
    // loss the encoder prepares for. A report older than 5 s no longer counts (that listener left, or runs an older version)
    std::uint32_t worst = 0;
    bool reported = false;
    {
      std::lock_guard<std::mutex> lock(feedback_mutex);
      for (auto it = listener_reports.begin(); it != listener_reports.end(); ) {
        if (now - it->second.at_ms > 5000) {
          it = listener_reports.erase(it);
          continue;
        }
        worst = std::max<std::uint32_t>(worst, it->second.loss);
        reported = true;
        ++it;
      }
    }
    copies = !reported || worst < 2 ? 1 : worst < 8 ? 2 : 3;
    std::int32_t loss = reported ? (std::int32_t)std::min<std::uint32_t>(worst, 30) : 1; // little of it is left after the copies
    if (loss != expected_loss) {
      encoder.set_expected_loss(loss);
      expected_loss = loss;
    }

    if (std::int32_t wanted = bitrate.load(std::memory_order_relaxed); wanted != encoder_bitrate) {
      encoder.set_bitrate(wanted);
      encoder_bitrate = wanted;
    }

    std::array<std::uint8_t, fan::audio::stream_max_packet> opus;
    std::int32_t size = encoder.encode(pcm, opus.data(), (std::int32_t)opus.size());
    if (size <= 0) {
      return;
    }
    std::uint16_t sequence = send_sequence++;
    std::array<voice_packet::copy_t, 3> earlier;
    std::size_t earlier_count = 0;
    std::vector<std::uint8_t> body;
    std::lock_guard<std::mutex> lock(outgoing_mutex);
    for (std::uint16_t back = 1; back <= copies; ++back) {
      std::uint16_t q = (std::uint16_t)(sequence - back);
      auto& e = sent[q % sent_count];
      if (!e.present || e.sequence != q) {
        break;
      }
      earlier[earlier_count++] = voice_packet::copy_t{back, e.data.data(), e.data.size()};
    }
    voice_packet::pack(body, opus.data(), (std::size_t)size, earlier.data(), earlier_count);
    auto& mine = sent[sequence % sent_count];
    mine.sequence = sequence;
    mine.present = true;
    mine.data.assign(opus.data(), opus.data() + size);

    std::vector<std::uint8_t> packet(sizeof(header_t) + body.size());
    ((header_t*)packet.data())->Sequence = sequence;
    std::memcpy(packet.data() + sizeof(header_t), body.data(), body.size());
    if (outgoing.size() < max_outgoing) {
      outgoing.push_back(std::move(packet));
    }
  }

fan::event::task_t voice_chat_t::sync() {
    int wanted = wanted_channel.load();
    int active = active_channel.load();
    if (active != -1 && (!ecps_backend.voice_known(channel_id_t((uint16_t)active)) ||
      joined_serial != ecps_backend.connection_serial.load())) {
      active_channel.store(active = -1);
    }
    if (active != -1 && active != wanted) {
      active_channel.store(-1);
      (void)co_await ecps_expected(ecps_backend.send_voice_join(channel_id_t((uint16_t)active), false));
      announced_muted.store(-1);
      active = -1;
    }
    if (wanted != -1 && active == -1 && ecps_backend.voice_known(channel_id_t((uint16_t)wanted))) {
      announced_muted.store((int)muted.load());
      joined_serial = ecps_backend.connection_serial.load();
      (void)co_await ecps_expected(ecps_backend.send_voice_join(channel_id_t((uint16_t)wanted), true, muted.load()));
      active_channel.store(active = wanted);
    }
    // the others see who muted themselves: tell the server when it changes
    if (active != -1 && announced_muted.load() != (int)muted.load()) {
      announced_muted.store((int)muted.load());
      (void)co_await ecps_expected(ecps_backend.send_voice_join(channel_id_t((uint16_t)active), true, muted.load()));
    }
    (void)co_await ecps_expected(ecps_backend.probe_voice());
    (void)co_await ecps_expected(ecps_backend.profile_tick());

    std::vector<std::vector<std::uint8_t>> packets;
    std::vector<std::uint16_t> resend;
    {
      std::lock_guard<std::mutex> lock(feedback_mutex);
      resend.swap(to_resend);
    }
    {
      std::lock_guard<std::mutex> lock(outgoing_mutex);
      packets.swap(outgoing);
      // what listeners asked for again: the packet as it first went, without copies (they have the ones around it)
      for (std::uint16_t q : resend) {
        auto& e = sent[q % sent_count];
        if (!e.present || e.sequence != q) {
          continue;
        }
        std::vector<std::uint8_t> packet(sizeof(header_t) + e.data.size());
        ((header_t*)packet.data())->Sequence = q;
        std::memcpy(packet.data() + sizeof(header_t), e.data.data(), e.data.size());
        packets.push_back(std::move(packet));
      }
    }

    // listening: missing packets are given up on with time too (the speaker may have stopped right after a loss),
    // and each speaker is told once a second how its voice arrives, with what to send again right away
    struct report_t {
      std::uint32_t speaker;
      std::uint8_t loss;
      std::vector<std::uint16_t> missing;
    };
    std::vector<report_t> reports;
    if (active != -1) {
      std::lock_guard<std::mutex> lock(speakers_mutex);
      std::int64_t now = now_ms();
      bool normalizing = normalize.load(std::memory_order_relaxed);
      for (auto& [session, speaker] : speakers) {
        if (!speaker || !speaker->receiving) {
          continue;
        }
        auto& s = *speaker;
        f32_t gain = 1.f;
        if (auto it = speaker_volumes.find(session); it != speaker_volumes.end()) {
          gain = it->second;
        }
        drain(session, s, gain, normalizing, now);
        bool second = now - s.report_at_ms >= 1000;
        if (s.to_ask.empty() && !(second && s.got + s.missed > 0)) {
          continue;
        }
        report_t r;
        r.speaker = session;
        r.loss = (std::uint8_t)(s.got + s.missed ? std::min<std::uint32_t>(s.missed * 100 / (s.got + s.missed), 100) : 0);
        r.missing.swap(s.to_ask);
        if (second) {
          s.report_at_ms = now;
          s.got = s.missed = 0;
        }
        reports.push_back(std::move(r));
      }
    }
    for (const auto& r : reports) {
      (void)co_await ecps_expected(ecps_backend.write_voice_feedback(channel_id_t((uint16_t)active), r.speaker, r.loss, r.missing));
    }
    for (const auto& packet : packets) {
      if (active != -1) {
        (void)co_await ecps_expected(ecps_backend.write_voice(channel_id_t((uint16_t)active), packet.data(), packet.size()));
      }
    }
  }

void voice_chat_t::on_packet(channel_id_t channel_id, std::uint32_t session, const std::uint8_t* data, std::uintptr_t size) {
    if (active_channel.load() != (int)channel_id.i || deafened.load()) {
      return;
    }
    std::lock_guard<std::mutex> lock(speakers_mutex);
    f32_t gain = 1.f;
    if (auto it = speaker_volumes.find(session); it != speaker_volumes.end()) {
      gain = it->second;
    }
    auto& speaker = speakers[session];
    if (!speaker) {
      speaker = std::make_unique<speaker_t>();
      speaker->decoder.open();
    }
    if (!speaker->decoder.state) {
      return;
    }
    bool normalizing = normalize.load(std::memory_order_relaxed);
    if (!normalizing) {
      speaker->norm_gain = 1.f;
      speaker->norm_level = 0.f;
    }
    auto& s = *speaker;
    std::int64_t now = now_ms();
    std::uint16_t sequence = ((const header_t*)data)->Sequence;
    const std::uint8_t* payload = data + sizeof(header_t);
    std::size_t payload_size = size - sizeof(header_t);
    std::int16_t gap = (std::int16_t)(sequence - s.expected_sequence);

    if (s.receiving && gap < 0 && gap > -max_late) {
      // already played or given up on. A given up one coming now (a resend, or late on the way) means the buffer
      // is shorter than the way it takes: keep more of this voice buffered
      auto given = std::find(s.given_up.begin(), s.given_up.end(), sequence);
      if (given != s.given_up.end()) {
        *given = (std::uint16_t)(sequence + 0x8000);
        mixer.grow_target(session);
      }
      return;
    }
    if (!s.receiving || gap < 0 || gap >= (std::int16_t)speaker_t::held_count) {
      // the first packet, or the stream jumped (the speaker's app started again): start over from this one
      for (auto& h : s.held) {
        h.present = false;
      }
      s.to_ask.clear();
      s.expected_sequence = sequence;
      s.newest = (std::uint16_t)(sequence - 1);
      s.waiting_since_ms = 0;
      s.concealed_run = 0;
    }
    else if (gap == 0 && now - s.arrived_ms < 300 && mixer.buffered(session) == 0) {
      // in the middle of talking, the next packet in order, but the buffer already ran dry: the packets come
      // later than the buffer covers
      mixer.grow_target(session);
    }
    s.receiving = true;
    s.arrived_ms = now;
    s.heard_at_ms = now;

    auto hold = [&](std::uint16_t seq, const std::uint8_t* bytes, std::size_t n) {
      if ((std::int16_t)(seq - s.expected_sequence) < 0) {
        return;
      }
      auto& h = s.held[seq % speaker_t::held_count];
      if (h.present && h.sequence == seq) {
        return;
      }
      h.sequence = seq;
      h.present = true;
      h.data.assign(bytes, bytes + n);
    };
    hold(sequence, payload, payload_size);
    // the copies of earlier packets it carries fill in what was lost
    std::array<voice_packet::copy_t, 8> copies;
    std::size_t copy_count = voice_packet::unpack(payload, payload_size, copies.data(), copies.size());
    for (std::size_t i = 0; i < copy_count; ++i) {
      hold((std::uint16_t)(sequence - copies[i].back), copies[i].data, copies[i].size);
    }

    // the ones between the newest before and this one that are still missing: lost, asked for again
    s.got += 1;
    if ((std::int16_t)(sequence - s.newest) > 0) {
      for (std::uint16_t q = (std::uint16_t)(s.newest + 1); q != sequence; ++q) {
        auto& h = s.held[q % speaker_t::held_count];
        if (h.present && h.sequence == q) {
          continue;
        }
        s.missed += 1;
        if (s.to_ask.size() < 16) {
          s.to_ask.push_back(q);
        }
      }
      s.newest = sequence;
    }
    // a copy may have brought one that was going to be asked for
    std::erase_if(s.to_ask, [&](std::uint16_t q) {
      auto& h = s.held[q % speaker_t::held_count];
      return h.present && h.sequence == q;
    });
    drain(session, s, gain, normalizing, now);
  }

// Plays what is held, in order. A missing packet is waited for while the buffer still has sound for more than two
// packets: its copy in a later packet or a resend may still come. Then it is given up: rebuilt from the FEC in the
// next packet when that one is here, otherwise guessed (a few in a row at most, then silence)
void voice_chat_t::drain(std::uint32_t session, speaker_t& s, f32_t gain, bool normalizing, std::int64_t now) {
    std::array<f32_t, fan::audio::stream_frame_size * fan::audio::stream_channels> pcm;
    while ((std::int16_t)(s.newest - s.expected_sequence) >= 0) {
      auto& h = s.held[s.expected_sequence % speaker_t::held_count];
      if (h.present && h.sequence == s.expected_sequence) {
        std::int32_t frames = s.decoder.decode(h.data.data(), (std::int32_t)h.data.size(), pcm.data());
        h.present = false;
        s.expected_sequence++;
        s.waiting_since_ms = 0;
        s.concealed_run = 0;
        if (frames > 0) {
          play(session, s, pcm.data(), frames, true, gain, normalizing);
        }
        continue;
      }
      if (!s.waiting_since_ms) {
        s.waiting_since_ms = now;
      }
      bool out_of_time = mixer.buffered(session) < fan::audio::stream_frame_size * 2 || now - s.waiting_since_ms > 300 ||
        (std::int16_t)(s.newest - s.expected_sequence) >= (std::int16_t)(speaker_t::held_count / 2);
      if (!out_of_time) {
        break;
      }
      std::uint16_t after = (std::uint16_t)(s.expected_sequence + 1);
      auto& next = s.held[after % speaker_t::held_count];
      std::int32_t frames = 0;
      if (next.present && next.sequence == after) {
        frames = s.decoder.decode_fec(next.data.data(), (std::int32_t)next.data.size(), pcm.data());
      }
      if (frames <= 0 && s.concealed_run < max_concealed) {
        frames = s.decoder.conceal(pcm.data());
      }
      s.concealed_run++;
      s.given_up[s.given_up_at++ % s.given_up.size()] = s.expected_sequence;
      std::erase(s.to_ask, s.expected_sequence);
      s.expected_sequence++;
      if (frames > 0) {
        play(session, s, pcm.data(), frames, false, gain, normalizing);
      }
    }
  }

void voice_chat_t::play(std::uint32_t session, speaker_t& s, f32_t* pcm, std::int32_t frames, bool heard, f32_t gain,
  bool normalizing) {
    std::int32_t samples = frames * (std::int32_t)fan::audio::stream_channels;
    if (heard) {
      f32_t peak = 0.f;
      for (std::int32_t i = 0; i < samples; ++i) {
        peak = std::max(peak, std::abs(pcm[i]));
      }
      s.level = peak;
      // the evening out first, then your own volume for this person on top of it
      if (normalizing) {
        s.normalize(pcm, samples);
      }
    }
    else if (normalizing) {
      // a gap filled in: the gain the voice has now, without learning from it
      for (std::int32_t i = 0; i < samples; ++i) {
        pcm[i] = std::clamp(pcm[i] * s.norm_gain, -1.f, 1.f);
      }
    }
    if (gain != 1.f) {
      for (std::int32_t i = 0; i < samples; ++i) {
        pcm[i] *= gain;
      }
    }
    mixer.push(session, pcm, frames);
  }

void voice_chat_t::on_feedback(channel_id_t channel_id, std::uint32_t listener, std::uint8_t loss,
  const std::uint16_t* missing, std::uint8_t count) {
    if (active_channel.load() != (int)channel_id.i) {
      return;
    }
    std::lock_guard<std::mutex> lock(feedback_mutex);
    listener_reports[listener] = listener_report_t{std::min<std::uint8_t>(loss, 100), now_ms()};
    for (std::uint8_t i = 0; i < count && to_resend.size() < 64; ++i) {
      if (std::find(to_resend.begin(), to_resend.end(), missing[i]) == to_resend.end()) {
        to_resend.push_back(missing[i]);
      }
    }
  }

void voice_chat_t::set_user_volume(std::uint32_t session, f32_t volume) {
    std::lock_guard<std::mutex> lock(speakers_mutex);
    if (volume >= 0.999f && volume <= 1.001f) {
      speaker_volumes.erase(session);
    }
    else {
      speaker_volumes[session] = std::clamp(volume, 0.f, 2.f);
    }
  }

bool voice_chat_t::is_talking(std::uint32_t session) {
    std::int64_t now = now_ms();
    if (session == (std::uint32_t)ecps_backend.session_id.i) {
      return capture.is_running() && now - loud_at_ms.load(std::memory_order_relaxed) <= hold_ms;
    }
    std::lock_guard<std::mutex> lock(speakers_mutex);
    auto it = speakers.find(session);
    return it != speakers.end() && now - it->second->heard_at_ms <= hold_ms;
  }

f32_t voice_chat_t::talk_level(std::uint32_t session) {
    std::int64_t now = now_ms();
    f32_t peak = 0.f;
    if (session == (std::uint32_t)ecps_backend.session_id.i) {
      if (capture.is_running() && now - loud_at_ms.load(std::memory_order_relaxed) <= hold_ms) {
        peak = level.load(std::memory_order_relaxed);
      }
    }
    else {
      std::lock_guard<std::mutex> lock(speakers_mutex);
      auto it = speakers.find(session);
      if (it != speakers.end() && now - it->second->heard_at_ms <= 150) {
        peak = it->second->level;
      }
    }
    if (peak <= 0.f) {
      return 0.f;
    }
    return std::clamp((20.f * std::log10(peak) + 50.f) / 50.f, 0.f, 1.f);
  }
