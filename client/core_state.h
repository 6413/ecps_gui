// Everything of the client but the render thread and its gui: the backend, audio, voice chat, MIDI, the updater.
// Compiled as the module ecps.core (ecps_core.ixx); the sources that don't use the gui import only that, so an edit
// to a gui header doesn't recompile them
#pragma once

#include "gui_std.h"

#ifndef ECPS_APP_MODULE
import fan;
import fan.fmt;

import fan.graphics.video.screen;
import fan.graphics.stb;
import fan.graphics.webp;
using namespace fan::graphics;
#endif

#include "expected_task.h"

#include "midi/midi_synth.h"
#include "midi/midi_input.h"
#include "midi/midi_worker.h"
#include "midi/midi_sac_bank.h"
#include "frame_assembler.h"
#include "notify_sounds.h"
#include "arrivals.h"

// the gui fonts and their size are in fan's settings (Graphics), saved in fan_settings.json
fan::graphics::gui::settings_menu_t* fan_settings_menu();

#if defined(_WIN32)
#include <shellapi.h>
#pragma comment(lib, "shell32.lib")
#endif

// The graphics card encoders this computer can run, as "NVIDIA (h264_nvenc)": the encoder is in the bundled FFmpeg
// and the driver library it needs loads. Opening a real encoder for each would take long at start
std::vector<std::string> find_gpu_encoders(const std::vector<std::string>& compiled);


// frames wait here for the decoder thread, decoding on the network thread would
// leave incoming packets sitting in the socket while a frame is being decoded
struct decode_queue_t {
  // about half a second at 60 fps. It was 4: a short stall of the decode thread (the GPU busy with a game, the
  // window drawing slowly) filled it, every frame in it was thrown away, and the picture froze until a keyframe came,
  // though decoding takes about a millisecond and would have caught up at once
  static constexpr size_t max_size = 30;

  // own: your own frames for the corner preview, beside the watched ones so the one decode thread waits for both.
  // due: a watched frame is taken out no sooner than this (fan::event::now time), 0 at once. Frames that pile up
  // (the wait grew too long) come out at once
  // came: when it came or would have come the fastest way, 0 now (for the pointer, stream_cursor_t)
  bool push(std::vector<uint8_t> frame, bool own = false, std::uint64_t due = 0, std::uint64_t came = 0);
  bool pop(std::vector<uint8_t>& frame, bool& own);
  // the due time of the watched frame pop gave last, 0 none (decode thread only)
  std::uint64_t popped_due = 0;
  std::uint64_t popped_came = 0;
  // Frames held for their time come out at once past this many. It was 4: holding 50 ms is 3 frames waiting at
  // 60 fps, a burst of big frames (much motion) made it 4 and they came out at once instead of at their times, the
  // stutter with motion. Now only a real pile up (0.4 s at 60 fps) skips the waiting (below max_size, which throws all away)
  static constexpr size_t pile_up = 24;

  std::mutex mutex;
  std::condition_variable cv;
  std::deque<std::vector<uint8_t>> frames;
  std::deque<std::uint64_t> frames_due, frames_came;
  std::deque<std::vector<uint8_t>> own_frames;
};
extern decode_queue_t decode_queue;

// the game comes first when the cpu is full
void lower_thread_priority();

// the sender runs on a 1 ms event loop timer, which windows runs at 15.6 ms by default.
// behind a fullscreen game windows would also throttle the process, so opt out of that
void request_precise_timers();

// the decoded frames waiting to be shown, oldest first, one taken per draw. Frames arrive a few ms early or late:
// a window that draws as often as the stream sends (60 frames on a 60 Hz screen) then finds none at one draw and two
// at the next. The second one waiting is the buffer that keeps the picture smooth from then on, a frame later; it
// was thrown away after 30 draws to catch up, so the next late frame showed the picture stand and then jump, about
// every half second. Now a frame is skipped only when more than that one has waited at every draw for a second.
// When full, the oldest is dropped so the delay can't grow.
// Frames swap in and out so the plane buffers get reused, a new 1080p frame would page fault 3 mb
struct latest_frame_t {
  using frame_t = fan::graphics::screen_decode_t::decode_data_t;
  static constexpr std::size_t slot_count = 4;
  // draws looked over before a frame is skipped, and the fewest frames found waiting at one of them
  static constexpr int backlog_window = 60;
  int window_draws = 0;
  std::size_t least_waiting = slot_count;
  // the stream's frame interval, smoothed, and when the last frame was taken: a window drawing faster than the
  // stream (a 144 Hz screen) holds a frame that came right after the previous one, so a pair shows evenly
  std::chrono::steady_clock::time_point last_publish{}, last_take{}, last_draw{};
  int draws_since_take = 0;
  std::chrono::nanoseconds interval{0};
  // how often the window draws, smoothed: the holding is only for a window drawing much faster than the stream. On
  // a screen as fast as the stream (60 on 60 Hz) a held frame waited a whole refresh, a stutter of its own
  std::chrono::nanoseconds draw_interval{0};

  // came: see decode_queue_t::push, take gives back that of the frame it took
  void publish(frame_t& frame, std::uint64_t came = 0);
  // pace: hold a frame that came too soon after the previous one (in front; behind a game every frame shows at once)
  bool take(frame_t& frame, bool pace, std::uint64_t* came = nullptr);
  // until a frame is waiting or the time comes, whichever is first: the window draws when a frame arrives
  // true: there is one
  bool wait(std::chrono::steady_clock::time_point until) {
    std::unique_lock<std::mutex> lock(mutex);
    return arrived.wait_until(lock, until, [this] { return count > 0; });
  }
  std::condition_variable arrived;

  std::mutex mutex;
  std::array<frame_t, slot_count> slots;
  std::array<std::uint64_t, slot_count> slots_came {};
  std::size_t head = 0;
  std::size_t count = 0;
  std::uint64_t dropped = 0;
};

// ms per frame, smoothed. the stream stats show these to tell what limits the frame rate
struct stage_time_t {
  void add(std::uint64_t ns);
  std::atomic<f32_t> ms = 0.f;
};
struct stage_scope_t {
  ~stage_scope_t();
  stage_time_t& stage;
  std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();
};
struct stage_times_t {
  stage_time_t capture, encode, decode, upload;
};
extern stage_times_t stage_times;

// how often the window is drawn, measured over each second by the render loop: a stream decoded at 60 still
// looks like 15 when the window only draws 15 times a second
struct draw_rate_t {
  std::atomic<f32_t> fps{0.f};
  std::atomic<f32_t> slowest_ms{0.f};  // the longest single frame in that second
};
extern draw_rate_t draw_rate;

struct render_thread_t;
#include "ecps_macros.h"

extern std::atomic<render_thread_t*> render_thread_ptr;

render_thread_t* get_render_thread();


extern std::atomic<bool> render_thread_ready;

// the encoder and decoder threads are detached and use the render thread's state and the globals.
// They must be gone before either is destroyed, so everything that ends the program stops them first
extern std::atomic<bool> app_stopping;
extern std::atomic<int> worker_threads_active;

struct worker_thread_scope_t {
  ~worker_thread_scope_t() {
    worker_threads_active.fetch_sub(1);
  }
};

// lets go of the screen capture, the next read opens it again (on Wayland: asks which screen or window).
// A fan older than close_screen() still builds, it just keeps the old capture until restart. The generic lambda
// makes the requires check dependent, so a missing member is not an error
std::vector<std::string> clipboard_file_paths();
std::string clipboard_image_file();
// window: the app's window (Windows needs an owner to set the clipboard)
bool clipboard_set_image(const std::string& path, void* window);
// a quick "is there a picture on the clipboard" check (Windows only, elsewhere false). The picture itself is saved
// by clipboard_image_begin in the background, so the render thread never waits for it; clipboard_image_take hands
// over the ones that finished
bool clipboard_has_image();
void clipboard_image_begin();
std::vector<std::string> clipboard_image_take();




inline void close_capture(auto& encoder) {
  if constexpr (requires { encoder.close_screen(); }) {
    encoder.close_screen();
  }
}

void stop_worker_threads();
// stops them and ends the process, does not return
[[noreturn]] void end_program();
// stops waiting for a pick in the Linux share dialog (ecps_encode.cpp)
void cancel_capture_open();

#include "backend.h"

extern fan::window::input_injector_t host_input;

struct audio_share_t {
  using header_t = ecps_backend_t::ScreenShare_AudioHeader_t;

  using capture_options_t = fan::audio::loopback_capture_t::options_t;

  // early_*: the device is opened already, nothing is sent or heard yet. Opening one takes 15 to 50 ms and holds up the
  // caller's frame: after an update that happens while the new window is still hidden
  void update(bool share, bool play, f32_t volume, const capture_options_t& options, bool early_share = false, bool early_play = false);


  // discord started or restarted since the capture began, so the excluded tree is stale
  bool discord_changed(const capture_options_t& options);


  void encode(const f32_t* pcm);


  fan::event::task_t send_pending();


  void on_packet(const std::uint8_t* data, std::uintptr_t size);


  // Brings the stream's sound up (or down) to about where voices sit. A game or video is often mixed far quieter
  // than speech, and voices are normalized, so the stream sounded weak next to the voice chat even at 200%. Follows
  // the loudness over a second or two, not word by word, so the game's own loud and quiet moments stay, and never
  // lets a peak past full scale
  struct leveler_t {
    f32_t level = 0.f;
    f32_t gain = 1.f;

    void reset() {
      level = 0.f;
      gain = 1.f;
    }

    void apply(f32_t* pcm, std::int32_t frames) {
      constexpr f32_t silence = 0.003f;  // about -50 dB: below it the level is left as it was
      constexpr f32_t target = 0.09f;    // about -21 dB, the level voices are normalized to
      constexpr f32_t min_gain = 0.5f;
      constexpr f32_t max_gain = 6.f;    // +15 dB
      std::int32_t samples = frames * (std::int32_t)fan::audio::stream_channels;
      if (samples <= 0) {
        return;
      }
      f64_t sum = 0.0;
      for (std::int32_t i = 0; i < samples; ++i) {
        sum += (f64_t)pcm[i] * pcm[i];
      }
      f32_t rms = (f32_t)std::sqrt(sum / samples);
      f32_t from = gain;
      if (rms > silence) {
        // up fast when it gets louder, down slowly when it gets quieter (a quiet scene stays quiet for a while)
        level = level <= 0.f ? rms : level + (rms - level) * (rms > level ? 0.2f : 0.02f);
        f32_t wanted = std::clamp(target / level, min_gain, max_gain);
        gain += (wanted - gain) * (wanted < gain ? 0.25f : 0.025f);
      }
      // the gain moves smoothly over the packet, a step would click
      for (std::int32_t f = 0; f < frames; ++f) {
        f32_t g = from + (gain - from) * ((f32_t)(f + 1) / frames);
        for (std::uint32_t c = 0; c < fan::audio::stream_channels; ++c) {
          f32_t& s = pcm[f * fan::audio::stream_channels + c];
          s *= g;
          // a soft knee above 0.8 instead of a hard clip, so boosted peaks don't crackle
          f32_t a = std::abs(s);
          if (a > 0.8f) {
            f32_t over = a - 0.8f;
            s = std::copysign(0.8f + 0.2f * over / (over + 0.2f), s);
          }
        }
      }
    }
  };

  static constexpr std::size_t max_outgoing = 25;
  static constexpr std::int16_t max_concealed = 3;
  static constexpr std::int16_t max_late = 50;

  // the receiving side evens out the stream's volume (the "Even out volume" setting)
  std::atomic<bool> leveling = true;
  leveler_t leveler;
  // and the sending side too, before encoding: a viewer on an older version hears it evened out as well. A game's
  // own output (what capturing just its window records) is often far quieter than what Sonar or the volume mixer
  // make of it on the speakers

  // the shared sound's bitrate, picked in the settings
  static constexpr std::int32_t default_bitrate = 128000;
  std::atomic<std::int32_t> bitrate = default_bitrate;
  std::int32_t encoder_bitrate = 0;

  fan::audio::loopback_capture_t capture;
  fan::audio::opus_encoder_t encoder;
  fan::audio::opus_decoder_t decoder;
  fan::audio::live_player_t player;
  std::mutex outgoing_mutex;
  std::vector<std::vector<std::uint8_t>> outgoing;
  std::uint16_t send_sequence = 0;
  std::uint16_t expected_sequence = 0;
  bool receiving = false;
  bool capture_failed = false;
  bool player_failed = false;
  std::atomic<bool> play_enabled = false;
  std::atomic<bool> send_enabled = false;
  capture_options_t capture_options;
  bool exclude_failed = false;
  std::chrono::steady_clock::time_point last_discord_check;
};
extern audio_share_t audio_share;

struct voice_chat_t {
  using header_t = ecps_backend_t::ScreenShare_AudioHeader_t;
  using channel_id_t = ecps_backend_t::Protocol_ChannelID_t;

  struct settings_t {
    std::string device;
    f32_t gain = 1.f;
    f32_t threshold = 0.02f;
    f32_t volume = 1.f;
    std::string output_device;
    bool echo_cancel = false;
    bool noise_suppress = true;
    bool normalize = false;
    bool push_to_talk = false;
    std::int32_t bitrate = 64000;
  };
  struct speaker_t {
    fan::audio::opus_decoder_t decoder;
    std::uint16_t expected_sequence = 0;
    bool receiving = false;
    // packets that came before their turn (one before them is missing), by Sequence % held_count. A missing one is
    // waited for while there is still sound buffered: a copy in a later packet or a resend can bring it
    struct held_t {
      std::uint16_t sequence = 0;
      bool present = false;
      std::vector<std::uint8_t> data;
    };
    static constexpr std::uint16_t held_count = 64;
    std::array<held_t, held_count> held;
    std::uint16_t newest = 0;
    std::int64_t waiting_since_ms = 0;
    std::int64_t arrived_ms = 0;
    std::int32_t concealed_run = 0;
    // given up on (guessed): one of them coming later means the buffer is too short for resends
    std::array<std::uint16_t, 8> given_up{};
    std::uint32_t given_up_at = 0;
    // to ask the speaker for again, and the loss over the current second for the report
    std::vector<std::uint16_t> to_ask;
    std::uint32_t got = 0, missed = 0;
    std::int64_t report_at_ms = 0;
    std::int64_t heard_at_ms = 0;
    // the peak of the last decoded packet
    f32_t level = 0.f;
    // voice normalization: how loud this one speaks (followed slowly, only while they are talking) and the gain
    // that brings it to a fixed level
    f32_t norm_level = 0.f;
    f32_t norm_gain = 1.f;

    // Brings the voice in pcm (samples, interleaved) towards a fixed level and returns the gain it was given.
    // Quiet below the gate is left alone, so the pauses between words and the noise in them are not boosted. The
    // gain falls quickly when someone gets loud and rises slowly when they are quiet, so it doesn't pump, and never
    // takes the sound past full scale
    f32_t normalize(f32_t* pcm, std::int32_t samples) {
      constexpr f32_t gate = 0.004f;       // about -48 dB
      // Only speech teaches the level: breathing, keys and room noise above the gate taught it "a very quiet
      // speaker", the gain climbed towards its top while nobody talked, and the first words came out far too loud
      constexpr f32_t speech = 0.016f;     // about -36 dB
      constexpr f32_t target = 0.09f;      // about -21 dB, where speech sits comfortably
      constexpr f32_t min_gain = 0.35f;
      constexpr f32_t max_gain = 8.f;      // +18 dB
      if (samples <= 0) {
        return norm_gain;
      }
      f64_t sum = 0.0;
      f32_t peak = 0.f;
      for (std::int32_t i = 0; i < samples; ++i) {
        sum += (f64_t)pcm[i] * pcm[i];
        peak = std::max(peak, std::abs(pcm[i]));
      }
      f32_t rms = (f32_t)std::sqrt(sum / samples);
      if (rms > speech) {
        norm_level = norm_level <= 0.f ? rms : norm_level + (rms - norm_level) * (rms > norm_level ? 0.25f : 0.05f);
        f32_t wanted = std::clamp(target / norm_level, min_gain, max_gain);
        norm_gain += (wanted - norm_gain) * (wanted < norm_gain ? 0.2f : 0.03f);
      }
      f32_t gain = norm_gain;
      // and no packet comes out louder than twice the target, whatever the gain has grown to: the first word after a
      // silence can't blast before the gain has come down
      if (rms > gate) {
        gain = std::min(gain, target * 2.f / rms);
      }
      if (peak * gain > 0.97f) {
        gain = 0.97f / peak;
      }
      for (std::int32_t i = 0; i < samples; ++i) {
        pcm[i] *= gain;
      }
      return gain;
    }
  };

  static std::int64_t now_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
  }

  void join(channel_id_t channel_id);

  void leave();

  bool is_wanted(channel_id_t channel_id) const;

  bool is_active() const;


  // early: the microphone is opened before the voice chat is joined, nothing of it is sent
  void update(const settings_t& settings, bool early = false);


  bool has_work() const;


  void encode(const f32_t* input);
  void send_frame(const f32_t* pcm, std::int64_t now);

  using voice_frame_t = std::array<f32_t, fan::audio::stream_frame_size * fan::audio::stream_channels>;
  // the sound just before the voice got loud enough to be sent (40 ms): words that start softly, an h or an s, lost
  // their beginning. Newest last. Only for the voice threshold, with push to talk nothing from before the key goes out
  struct before_t {
    voice_frame_t pcm;
    std::int64_t at_ms = 0;
  };
  std::array<before_t, 2> before;
  bool sending = false;


  fan::event::task_t sync();


  void on_packet(channel_id_t channel_id, std::uint32_t session, const std::uint8_t* data, std::uintptr_t size);


  void set_user_volume(std::uint32_t session, f32_t volume);


  bool is_talking(std::uint32_t session);


  // how loud someone is right now, 0..1 on a dB scale (-50 dB..0 dB). Only what is sent or heard: 0 when silent
  f32_t talk_level(std::uint32_t session);


  // one voice at 48 kHz, all of it for the voice (no FEC, the packets carry whole copies). Picked in the settings;
  // the encoder takes it on the capture's thread, which is the one using it
  static constexpr std::int32_t default_bitrate = 64000;
  std::atomic<std::int32_t> bitrate = default_bitrate;
  std::int32_t encoder_bitrate = 0;
  static constexpr std::int64_t hold_ms = 400;
  static constexpr std::size_t max_outgoing = 25;
  static constexpr std::int16_t max_concealed = 3;
  static constexpr std::int16_t max_late = 50;

  // Every step a voice takes, counted: where one stops on its way shows in the debug panel. Written from the
  // microphone's thread, the network's and the GUI's
  struct debug_t {
    std::atomic<std::uint64_t> recorded{0}, too_quiet{0}, key_up{0}, encoded{0}, encode_failed{0}, queue_full{0};
    std::atomic<std::uint64_t> no_channel{0}, sent{0}, send_failed{0}, asked_again{0}, reports{0}, passes{0};
    std::atomic<std::uint64_t> came{0}, other_channel{0}, while_deafened{0}, too_late{0};
    std::atomic<std::int64_t> recorded_ms{0}, encoded_ms{0}, sent_ms{0}, report_ms{0}, came_ms{0};
    // the loudest of the last moments: as recorded, and after echo cancelling and noise suppression
    std::atomic<f32_t> raw_peak{0.f}, clean_peak{0.f};
    // where the network's pass is, and since when: it waits there when it hangs
    std::atomic<const char*> step{"not running"};
    std::atomic<std::int64_t> step_ms{0}, slowest_ms{0};
    std::atomic<std::uint64_t> sent_at_report{0};

    std::mutex mutex;
    std::unordered_map<std::string, std::string> states;
    std::deque<std::pair<std::int64_t, std::string>> events;
    std::string last_error;
    std::int64_t looked_ms = 0;
    std::int64_t sound_ms = 0; // when the microphone last gave anything but zeros
  };
  debug_t debug;
  // names and values of all of it, the last changes after them
  std::vector<std::pair<std::string, std::string>> debug_values(const std::function<std::string(int, std::uint32_t)>& name_of);
  // once a second: notes what changed since, in the panel and the log
  void debug_watch();
  void debug_note(const std::string& text);
  void debug_step(const char* step);
  void debug_failed(const std::string& error);

  fan::audio::microphone_capture_t capture;
  fan::audio::opus_encoder_t encoder;
  fan::audio::echo_canceller_t echo;
  fan::audio::noise_suppressor_t noise;
  fan::audio::live_mixer_t mixer;
  std::future<bool> mixer_opening;
  bool mixer_open = false;
  bool mixer_failed = false;
  std::string output_device;
  std::atomic<bool> echo_cancel = false;
  bool echo_running = false;
  std::atomic<bool> noise_suppress = true;
  std::atomic<bool> normalize = false;
  bool noise_running = false;
  std::atomic<f32_t> level = 0.f;
  std::mutex outgoing_mutex;
  std::vector<std::vector<std::uint8_t>> outgoing;
  std::uint16_t send_sequence = 0;
  // the last packets sent (Opus only, by Sequence % sent_count): copies go into the next ones, and a listener can
  // ask for one again
  static constexpr std::uint16_t sent_count = 64;
  struct sent_t {
    std::uint16_t sequence = 0;
    bool present = false;
    std::vector<std::uint8_t> data;
  };
  std::array<sent_t, sent_count> sent;
  // copies of earlier packets in each one: 1 normally, more when a listener reports loss
  std::uint32_t copies = 1;
  std::int32_t expected_loss = -1;
  std::mutex feedback_mutex;
  struct listener_report_t {
    std::uint8_t loss = 0;
    std::int64_t at_ms = 0;
  };
  std::unordered_map<std::uint32_t, listener_report_t> listener_reports;
  std::vector<std::uint16_t> to_resend;
  void on_feedback(channel_id_t channel_id, std::uint32_t listener, std::uint8_t loss, const std::uint16_t* missing,
    std::uint8_t count);
  void play(std::uint32_t session, speaker_t& speaker, f32_t* pcm, std::int32_t frames, bool heard, f32_t gain, bool normalizing);
  void drain(std::uint32_t session, speaker_t& speaker, f32_t gain, bool normalizing, std::int64_t now);
  std::mutex speakers_mutex;
  std::unordered_map<std::uint32_t, std::unique_ptr<speaker_t>> speakers;
  // local playback volume per person, kept by session while they talk; the GUI remembers it by name
  std::unordered_map<std::uint32_t, f32_t> speaker_volumes;
  std::atomic<int> wanted_channel = -1;
  std::atomic<int> active_channel = -1;
  // the connection the voice join went over: a new one (the server restarted) needs the join again
  std::uint32_t joined_serial = 0;
  std::atomic<bool> muted = false;
  // what the server was last told about the microphone: 0 or 1, -1 when not in the voice chat
  std::atomic<int> announced_muted{-1};
  std::atomic<bool> deafened = false;
  // push to talk: the voice goes out only while the key is held, however loud
  std::atomic<bool> push_to_talk = false;
  std::atomic<bool> talk_key_down = false;
  std::atomic<f32_t> threshold = 0.02f;
  std::atomic<std::int64_t> loud_at_ms = 0;
  std::string device;
  bool capture_failed = false;
};
extern voice_chat_t voice_chat;

// MIDI a viewer plays is synthesized here, so the host needs no MIDI device or loopback driver.
// The pump thread only runs while there is sound, a note-off that never arrives dies out by itself.
struct midi_host_t {
  ~midi_host_t();

  void play(std::uint8_t status, std::uint8_t data1, std::uint8_t data2);

  void silence();

  bool start();

  void stop();

  static constexpr std::uint32_t block_frames = 240; // 5 ms
  fan::audio::midi_synth_t synth;
  fan::audio::live_player_t player;
  std::thread pump;
  std::thread loader;
  std::atomic<bool> running = false;
  bool failed = false;
};
extern midi_host_t midi_host;

#include "remote_logs.h"
extern remote_logs_t remote_logs;

#include "updater.h"
extern updater_t updater;

struct dynamic_config_t {
  static uint32_t get_target_framerate();

  static uint32_t pick_by_fps(uint32_t at_144, uint32_t at_120, uint32_t at_90, uint32_t at_60, uint32_t below) {
    uint32_t fps = get_target_framerate();
    return fps >= 144 ? at_144 : fps >= 120 ? at_120 : fps >= 90 ? at_90 : fps >= 60 ? at_60 : below;
  }

  static uint64_t get_adaptive_bucket_size() {
    return get_adaptive_bitrate() / 4;
  }

  static uint64_t get_adaptive_bitrate();

  static size_t get_adaptive_queue_size() {
    return pick_by_fps(10, 8, 6, 4, 3);
  }

  static size_t get_adaptive_chunk_count() {
    return pick_by_fps(50, 40, 30, 25, 20);
  }
};

// What happens to the encoded frames on the way out, for the perf log. Written by the encode thread and the network
// loop, read and reset once a second by the gui (perf_log_tick)
struct send_debug_t {
  std::atomic<std::uint64_t> queued{0};        // frames put in the send queue
  std::atomic<std::uint64_t> sent{0};          // frames sent whole
  std::atomic<std::uint64_t> flushed{0};       // frames thrown away from the queue when a keyframe came
  std::atomic<std::uint64_t> backlog_idrs{0};  // keyframes asked for because the queue was long
  std::atomic<std::uint64_t> lock_misses{0};   // frames lost because the queue was locked too long
  std::atomic<std::uint64_t> passes{0};        // send passes with something to send
  std::atomic<std::uint64_t> chunks{0};        // 1 KB packets sent
  std::atomic<std::uint64_t> cap_stops{0};     // passes that stopped at the packet limit with frames left
  std::atomic<std::uint64_t> bucket_stops{0};  // passes that stopped because the bitrate budget was used up
  std::atomic<std::uint64_t> send_us{0};       // time spent sending
  std::atomic<std::uint64_t> max_send_us{0};   // longest single pass
  std::atomic<std::uint64_t> max_gap_us{0};    // longest wait between passes while frames waited
  std::atomic<std::uint64_t> max_queue{0};     // most frames waiting at once
  std::atomic<std::uint64_t> queued_bytes_total{0}; // never reset: the send pacing reads the encoder's real rate from it

  static void raise(std::atomic<std::uint64_t>& value, std::uint64_t to);
};
extern send_debug_t send_debug;

// How evenly frames come at one point of the stream (out of the encoder, sent, arrived, shown), for the perf log:
// 60 frames a second still look like a stutter when they come two at once and then a gap. One thread marks, the gui
// reads and resets it every 30 s
struct frame_pacing_t {
  std::atomic<std::uint64_t> count{0};    // gaps measured
  std::atomic<std::uint64_t> sum_us{0};
  std::atomic<std::uint64_t> sum_sq{0};   // us squared, for the spread
  std::atomic<std::uint64_t> max_us{0};
  std::atomic<std::uint64_t> uneven{0};   // gaps over 1.5x the usual one: a frame came late (the next comes early)
  std::uint64_t last_ns = 0;              // the marking thread's own
  double usual_us = 0;

  void mark(std::uint64_t now_ns) {
    std::uint64_t previous = last_ns;
    last_ns = now_ns;
    if (!previous || now_ns <= previous) {
      return;
    }
    std::uint64_t us = (now_ns - previous) / 1000;
    // a pause (a still screen, the stream stopped) isn't a stutter
    if (us > 500'000) {
      return;
    }
    if (usual_us > 0 && us > usual_us * 1.5) {
      uneven.fetch_add(1, std::memory_order_relaxed);
    }
    usual_us = usual_us > 0 ? usual_us * 0.95 + us * 0.05 : (double)us;
    count.fetch_add(1, std::memory_order_relaxed);
    sum_us.fetch_add(us, std::memory_order_relaxed);
    sum_sq.fetch_add(us * us, std::memory_order_relaxed);
    send_debug_t::raise(max_us, us);
  }
  // "16.7 ms apart, +-2.1 (longest 41 ms, 3% late)", and starts over
  std::string take();
};
extern frame_pacing_t pacing_encoded, pacing_sent, pacing_arrived, pacing_shown;

// The clock for frame timing (steady, ns). fan::event::now() is the network loop's time in whole ms, kept from when the
// loop last woke: the sharer's frame times were rounded to the ms, and the decode thread waiting for a frame's time read
// a clock that stood still while the loop slept, frames came out a few ms off
inline std::uint64_t precise_now_ns() {
  return (std::uint64_t)std::chrono::duration_cast<std::chrono::nanoseconds>(
    std::chrono::steady_clock::now().time_since_epoch()).count();
}

// Windows: the watched frames come out at their times (playout_t), the window draws them and the screen shows each at
// its next refresh. Frames timed close to a refresh went to that one or the next by a ms of jitter: 60 fps on a 120 Hz
// screen showed some frames for 1 refresh and some for 3, a steady stutter though the frames came out evenly. The
// frames are shifted (offset_ns, added to their times) so they come out half a refresh from where they would go to the
// next refresh. When the stream and the screen don't divide evenly (60 fps on 165 Hz) there is no such place, nothing
// is shifted then
struct display_phase_t {
  // decode thread, a watched frame put out for drawing at now_ns. due_ns: the time it was given (playout_t, with the
  // offset), 0 none. Its place among the refreshes is measured from that time plus the usual delay to now, not from
  // now: waking and decoding move now by a ms or two, enough to hide a steady place at 120 Hz
  void on_published(std::uint64_t now_ns, std::uint64_t due_ns);
  // render thread, before taking a frame, in front with vsync: the draws then follow the refreshes of the window's own
  // screen. The compositor's timing is the main screen's, another screen's refresh can differ (240 Hz there, 120 Hz
  // where the window is)
  void on_draw(std::uint64_t now_ns);
  std::atomic<std::int64_t> offset_ns{0};
  std::atomic<float> locked_hz{0.f};   // the screen's refresh while locked to it, 0 not locked (for the log)
  std::atomic<bool> by_draws{false};   // locked to the window's draws, not the compositor's timing (for the log)
  // the draws' grid: a recent draw, the time between draws, when last confirmed (0 none)
  std::atomic<std::uint64_t> grid_anchor_ns{0}, grid_period_ns{0}, grid_at_ns{0};
private:
  std::uint64_t last_draw_ns = 0, anchor_ns = 0;
  double draw_period_ns = 0.0;
  int steady_draws = 0;
  double c = 0.0, s = 0.0;
  double lag_ns = 0.0;   // from the due time to put out, smoothed
  int seen = 0;
  std::uint64_t period_ns = 0, vblank_ns = 0, timing_at = 0;
};
extern display_phase_t display_phase;

// Two seconds of every watched frame's times, written once to the log, 30 s into watching and every 2 minutes after:
// each step's gaps one after the other, so the step where the frames get uneven can be seen
struct frame_trace_t {
  enum stage_e { made, arrived, due, decoding, published, taken, drawn, stage_count };
  // starts a trace (decode site, with the watched frame count)
  void maybe_start(std::uint64_t timed_frames) {
    if (timed_frames % 7200 == 1800 && !active.load(std::memory_order_relaxed)) {
      std::lock_guard<std::mutex> lock(mutex);
      for (auto& s : times) {
        s.clear();
      }
      active.store(true, std::memory_order_relaxed);
    }
  }
  void mark(stage_e stage, std::uint64_t ns) {
    if (!active.load(std::memory_order_relaxed)) {
      return;
    }
    std::lock_guard<std::mutex> lock(mutex);
    auto& s = times[stage];
    if (s.size() < (stage == drawn ? 2 * frames : frames)) {
      s.push_back(ns);
    }
    if (stage == taken && s.size() >= frames) {
      active.store(false, std::memory_order_relaxed);
      write();
    }
  }
private:
  static constexpr std::size_t frames = 120;
  void write();
  std::atomic<bool> active{false};
  std::mutex mutex;
  std::vector<std::uint64_t> times[stage_count];
};
extern frame_trace_t frame_trace;
