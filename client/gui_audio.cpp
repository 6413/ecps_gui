// Audio implementation, out of line.
#include "gui_std.h" // precompiled, first
#include "ecps_system.h"
#include "ecps_app.h"

// a gain slider shown as a percentage (1 = 100%), the way call apps show volume
static bool percent_slider(const char* id, f32_t* value, f32_t max = 2.f) {
  f32_t shown = *value * 100.f;
  f32_t shown_min = 0.f;
  f32_t shown_max = max * 100.f;
  bool changed = gui::slider_scalar(id, gui::get_imgui_data_type<f32_t>(), &shown, &shown_min, &shown_max,
    "%.0f%%", gui::slider_flags_always_clamp);
  if (changed) {
    *value = shown / 100.f;
  }
  return changed;
}

// a click on a speaker icon mutes and remembers the level, another brings it back
static void toggle_volume(f32_t* value, f32_t& previous) {
  if (*value > 0.f) {
    previous = *value;
    *value = 0.f;
  }
  else {
    *value = previous > 0.f ? previous : 1.f;
  }
}

// how long the last listing of the sound devices held the window's thread (ecps_threads.cpp tells it for a slow frame)
double sound_devices_ms = 0;

void render_thread_t::ecps_gui_t::render_share_audio_checkbox() {
    if (!fan::audio::loopback_capture_t::is_supported()) {
      return;
    }
    if (gui::settings_switch(fan::tr("Share audio"), &stream_settings.share_audio, fan::tr("Send your computer's sound"))) {
      save_audio_settings();
    }
    if (!stream_settings.share_audio) {
      return;
    }

    auto listing_from = std::chrono::steady_clock::now();
    auto& devices = refresh_loopback_devices(false);
    sound_devices_ms += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - listing_from).count();
    static bool combo_was_open = false;
    std::string preview = stream_settings.audio_device.empty() ? devices.front().name : std::string(fan::tr("(unplugged device)"));
    for (const auto& device : devices) {
      if (!stream_settings.audio_device.empty() && device.id == stream_settings.audio_device) {
        preview = device.name;
      }
    }

    bool combo_open = false;
    gui::settings_row(fan::tr("Device"), [&] {
    combo_open = gui::begin_combo("##audio_device", preview);
    if (combo_open) {
      // re-list on open so newly plugged devices show up
      if (!combo_was_open) {
        refresh_loopback_devices(true);
      }
      for (const auto& device : devices) {
        gui::push_id(device.id.empty() ? std::string("default") : device.id);
        if (gui::selectable(device.name, device.id == stream_settings.audio_device)) {
          stream_settings.audio_device = device.id;
          save_audio_settings();
        }
        gui::pop_id();
      }
      gui::end_combo();
    }
    });
    combo_was_open = combo_open;

    auto& settings = stream_settings.audio_devices[stream_settings.audio_device];
    bool can_exclude = fan::audio::loopback_capture_t::can_exclude_processes();
    bool one_window = can_exclude && shared_window_pid() != 0;
    bool default_device = stream_settings.audio_device.empty();
    bool exclude = can_exclude && settings.exclude_discord;
    if (one_window) {
      settings_hint(audio_share.capture.is_running() && !audio_share.capture.get_included_pid()
        ? fan::tr("Could not record only the shared window's app, recording the device")
        : fan::tr("Only the shared window's app is heard"));
    }
    else if (!default_device) {
      settings_hint(fan::tr("Records only what plays on this device"));
    }
    // the notes below are about leaving out Discord, which only the default output does
    exclude = exclude && default_device && !one_window;
    if (exclude && !find_sonar_gaming().empty()) {
      settings_hint(fan::tr("Sonar: recording Sonar - Gaming (Discord and mic stay on Chat/Mic)"));
    }
    else if (exclude && audio_share.capture.is_running()) {
      settings_hint(audio_share.capture.get_excluded_pid()
        ? fan::tr("Recording all apps except Discord")
        : audio_share.exclude_failed ? fan::tr("Could not exclude Discord, recording the device") : fan::tr("Discord is not running"));
    }

    gui::settings_row(fan::tr("Level"), [&] {
      percent_slider("##audio_gain", &settings.gain);
      if (gui::is_item_deactivated_after_edit()) {
        save_audio_settings();
      }
    });
  }

std::string render_thread_t::ecps_gui_t::find_sonar_gaming() {
    for (const auto& device : refresh_loopback_devices(false)) {
      if (device.name.find("Sonar - Gaming") != std::string::npos) {
        return device.id;
      }
    }
    return {};
  }

void render_thread_t::ecps_gui_t::render_play_audio_controls() {
    if (gui::settings_switch(fan::tr("Play audio"), &stream_settings.play_audio, fan::tr("Play the stream's sound"))) {
      save_audio_settings();
    }
    if (stream_settings.play_audio) {
      gui::settings_row(fan::tr("Volume"), [&] {
        if (gui::icon_button("##mute_audio_volume",
          stream_settings.audio_volume > 0.f ? icon_e::speaker : icon_e::speaker_muted,
          stream_settings.audio_volume > 0.f ? fan::tr("Mute") : fan::tr("Unmute"))) {
          toggle_audio_volume();
        }
        gui::same_line();
        percent_slider("##audio_volume", &stream_settings.audio_volume);
        if (gui::is_item_deactivated_after_edit()) {
          save_audio_settings();
        }
      });
      if (gui::settings_switch(fan::tr("Even out volume"), &stream_settings.audio_level,
        fan::tr("Brings quiet game or video sound up to the level of voices, in what you hear and what you share"))) {
        save_audio_settings();
      }
    }
  }

int render_thread_t::ecps_gui_t::voice_button_count(ecps_backend_t::Protocol_ChannelID_t channel_id) {
    if (!ecps_backend.voice_known(channel_id)) {
      return 0;
    }
    return voice_shown_on(channel_id) ? 2 : 1;
  }

void render_thread_t::ecps_gui_t::render_voice_buttons(ecps_backend_t::Protocol_ChannelID_t channel_id, f32_t size) {
    if (!ecps_backend.voice_known(channel_id)) {
      return;
    }
    bool in_voice = voice_shown_on(channel_id);
    if (in_voice) {
      bool deafened = voice_chat.deafened.load();
      if (gui::icon_button("##mute_others", deafened ? icon_e::speaker_muted : icon_e::speaker,
        deafened ? fan::trf("You hear no one. Click to hear everyone (key: {})", voice_key_text(action_toggle_deafen))
          : fan::trf("Mute everyone (key: {})", voice_key_text(action_toggle_deafen)),
        size, deafened ? icon_style_e::danger : icon_style_e::plain)) {
        voice_chat.deafened.store(!deafened);
        save_server_voice(true);
      }
      gui::same_line(0, 4.f);
    }
    if (gui::icon_button("##voice_chat", icon_e::headset, in_voice ? fan::tr("Leave the voice chat") : fan::tr("Join the voice chat (your mic starts muted)"),
      size, in_voice ? icon_style_e::accent : icon_style_e::plain)) {
      if (in_voice) {
        voice_chat.leave();
      }
      else {
        voice_chat.join(channel_id);
      }
      save_server_voice(!in_voice);
    }
  }

bool render_thread_t::ecps_gui_t::render_voice_switch(ecps_backend_t::Protocol_ChannelID_t channel_id) {
    // the voice chat and Mute others are buttons under the channel (render_channel_footer): here only what
    // must not be missed, that voice is off, the mic muted or everyone muted
    if (!ecps_backend.voice_known(channel_id)) {
      return false;
    }
    bool in_voice = voice_shown_on(channel_id);
    if (!in_voice && !gui::settings_filtering()) {
      // off, it is easy to miss that nobody hears you and you hear nobody: a red box with a warning sign, a click
      // on it turns the voice chat on
      std::string text = fan::tr("Voice chat is off: you don't hear the others and they don't hear you. Click to turn it on");
      f32_t width = gui::get_content_region_avail().x;
      f32_t sign = gui::get_font_size() * 1.6f;
      f32_t pad = 10.f;
      f32_t text_width = std::max(width - sign - pad * 3.f, 40.f);
      fan::vec2 text_size = gui::calc_text_size(text.c_str(), nullptr, false, text_width);
      f32_t height = std::max(text_size.y, sign) + pad * 2.f;
      fan::vec2 at = gui::get_cursor_screen_pos();
      bool clicked = gui::invisible_button("##voice_off_warning", fan::vec2(width, height));
      bool hovered = gui::is_item_hovered();
      auto* list = gui::get_window_draw_list();
      list->add_rect_filled(at, at + fan::vec2(width, height), hovered ? 0xc02828d8u : 0xa02020b8u, 6.f);
      list->add_rect(at, at + fan::vec2(width, height), 0xff4040ffu, 6.f, 0, 2.f);
      fan::vec2 c = at + fan::vec2(pad + sign * 0.5f, height * 0.5f);
      list->add_triangle_filled(c + fan::vec2(0, -sign * 0.5f), c + fan::vec2(sign * 0.55f, sign * 0.45f),
        c + fan::vec2(-sign * 0.55f, sign * 0.45f), 0xff30c8ffu);
      fan::vec2 mark = gui::calc_text_size("!");
      list->add_text(c - fan::vec2(mark.x * 0.5f, mark.y * 0.5f - sign * 0.08f), 0xff000000u, "!");
      list->add_text(nullptr, 0.f, at + fan::vec2(pad * 2.f + sign, (height - text_size.y) * 0.5f), 0xffffffffu,
        text.c_str(), nullptr, text_width);
      if (hovered) {
        gui::set_mouse_cursor(gui::mouse_cursor_hand);
      }
      if (clicked) {
        voice_chat.join(channel_id);
        save_server_voice(true);
      }
    }
    if (in_voice) {
      // the microphone is muted by clicking your own microphone in the list, or with its key
      // both kept per server (and the mic starts muted), so they can still be on from last time with nothing else
      // saying why it's quiet
      if (voice_chat.muted.load()) {
        settings_warning(fan::trf("Your microphone is muted: no one hears you. Key: {}", voice_key_text(action_toggle_mute)));
      }
      if (voice_chat.deafened.load()) {
        settings_warning(fan::trf("You hear no one in the voice chat. Key: {}", voice_key_text(action_toggle_deafen)));
      }
    }
    return in_voice;
  }

void render_thread_t::ecps_gui_t::render_audio_tab() {
    gui::push_style_var(gui::style_var_item_spacing, fan::vec2(8.f, settings_space(2.f)));
    gui::push_style_var(gui::style_var_frame_padding, fan::vec2(gui::get_style().FramePadding.x,
      std::max(gui::get_style().FramePadding.y, gui::get_font_size() * 0.22f)));
    gui::push_style_var(gui::style_var_frame_rounding, 5.f);
    gui::dummy(fan::vec2(0, 2.f));
    render_voice_settings();
    gui::pop_style_var(3);
    gui::dummy(fan::vec2(0, 6.f));
  }

void render_thread_t::ecps_gui_t::render_voice_settings() {
    if (!voice_chat.is_active()) {
      settings_hint(fan::tr("Join the voice chat of this channel to try these"));
    }

    if (std::uint32_t version = fan::audio::devices_version(); voice_inputs.empty() || version != voice_devices_version) {
      voice_devices_version = version;
      voice_inputs = fan::audio::get_microphone_devices();
      voice_outputs = fan::audio::get_loopback_devices();
    }
    auto device_row = [&](const char* label, const char* id, int index, std::string& chosen, std::string& chosen_name) {
      auto& devices = index == 0 ? voice_inputs : voice_outputs;
      std::string preview = devices.front().name;
      if (!chosen.empty()) {
        auto found = std::find_if(devices.begin(), devices.end(), [&](const auto& device) { return device.id == chosen; });
        if (found != devices.end()) {
          preview = found->name;
          if (chosen_name != found->name) {
            chosen_name = found->name;
            save_voice_settings();
          }
        }
        else if (chosen_name.empty()) {
          preview = fan::tr("(unplugged device)");
        }
        else {
          // only the default in the list: the system doesn't tell of its devices yet, that is not unplugged
          preview = devices.size() > 1 ? chosen_name + " " + fan::tr("(unplugged device)") : chosen_name;
        }
      }
      bool open = false;
      gui::settings_row(label, [&] {
        open = gui::begin_combo(id, preview);
        if (open) {
          if (!voice_combo_open[index]) {
            devices = index == 0 ? fan::audio::get_microphone_devices() : fan::audio::get_loopback_devices();
          }
          for (const auto& device : devices) {
            gui::push_id(device.id.empty() ? std::string("default") : device.id);
            if (gui::selectable(device.name, device.id == chosen)) {
              chosen = device.id;
              chosen_name = device.id.empty() ? std::string() : device.name;
              save_voice_settings();
              fan::audio::set_page_output(stream_settings.voice_output);
            }
            gui::pop_id();
          }
          gui::end_combo();
        }
      });
      voice_combo_open[index] = open;
    };

    settings_section_icon(icon_e::mic, fan::tr("INPUT"));
    settings_group_begin();
    device_row(fan::tr("Microphone"), "##voice_device", 0, stream_settings.voice_device, stream_settings.voice_device_name);
    gui::settings_row(fan::tr("Mic level"), [&] {
      bool muted = voice_chat.muted.load();
      if (gui::icon_button("##mute_mic", muted ? icon_e::mic_muted : icon_e::mic, muted ? fan::tr("Unmute mic") : fan::tr("Mute mic"))) {
        toggle_mic_mute();
      }
      gui::same_line();
      percent_slider("##voice_gain", &stream_settings.voice_gain);
      if (gui::is_item_deactivated_after_edit()) {
        save_voice_settings();
      }
    });
    gui::settings_row(fan::tr("Send above"), [&] {
      percent_slider("##voice_threshold", &stream_settings.voice_threshold, voice_meter_range);
      if (gui::is_item_deactivated_after_edit()) {
        save_voice_settings();
      }
    });

    fan::vec2 at = gui::get_cursor_screen_pos();
    f32_t width = gui::get_content_region_avail().x;
    f32_t level = std::min(voice_chat.level.load() / voice_meter_range, 1.f);
    f32_t mark = width * std::min(stream_settings.voice_threshold / voice_meter_range, 1.f);
    bool sending = voice_chat.is_talking((std::uint32_t)ecps_backend.session_id.i);
    auto* list = gui::get_window_draw_list();
    list->add_rect_filled(at, at + fan::vec2(width, 4.f), 0x30ffffffu, 2.f);
    list->add_rect_filled(at, at + fan::vec2(width * level, 4.f), sending ? 0xff60d060u : 0xff909090u, 2.f);
    list->add_rect_filled(at + fan::vec2(mark - 1.f, -2.f), at + fan::vec2(mark + 1.f, 6.f), 0xffffffffu);
    gui::dummy(fan::vec2(width, 6.f));
    // muted, the microphone isn't even opened: the meter stays empty, which looks like a broken mic
    if (voice_chat.muted.load()) {
      settings_warning(fan::tr("Your microphone is muted: no one hears you and the meter stays empty"));
    }
    if (voice_chat.capture_failed) {
      settings_hint(fan::tr("Could not open the microphone"));
    }

    bool echo_cancel = stream_settings.voice_echo_cancel;
    if (gui::settings_switch(fan::tr("Echo cancellation"), &echo_cancel,
      fan::tr("Stops echo when using speakers. Adds a little delay"))) {
      stream_settings.voice_echo_cancel = echo_cancel;
      save_voice_settings();
    }
    bool noise_suppress = stream_settings.voice_noise_suppress;
    if (gui::settings_switch(fan::tr("Noise suppression"), &noise_suppress,
      fan::tr("Removes background noise like fans and hum"))) {
      stream_settings.voice_noise_suppress = noise_suppress;
      save_voice_settings();
    }
    // microphones made by a program that can clean the voice itself: cleaned twice it sounds thin and muffled
    if (noise_suppress && !voice_inputs.empty()) {
      const std::string* name = &voice_inputs.front().name;
      for (const auto& input : voice_inputs) {
        if (!stream_settings.voice_device.empty() && input.id == stream_settings.voice_device) {
          name = &input.name;
        }
      }
      for (const char* program : {"Sonar", "NVIDIA Broadcast", "RTX Voice", "Krisp"}) {
        if (name->find(program) != std::string::npos) {
          settings_hint(fan::trf("If {} removes noise too, turn one of them off: twice makes your voice sound muffled", program));
          break;
        }
      }
    }
    bool normalize = stream_settings.voice_normalize;
    if (gui::settings_switch(fan::tr("Voice normalization"), &normalize,
      fan::tr("Evens out loud and quiet voices"))) {
      stream_settings.voice_normalize = normalize;
      save_voice_settings();
    }
    bool push_to_talk = stream_settings.voice_push_to_talk;
    std::string talk_key = voice_key_text(action_push_to_talk);
    if (gui::settings_switch(fan::tr("Push to talk"), &push_to_talk,
      fan::trf("Sends your voice only while the key is held. Key: {}", talk_key).c_str())) {
      stream_settings.voice_push_to_talk = push_to_talk;
      save_voice_settings();
    }

    settings_group_end();

    // how good what you send sounds: ready choices, each with its bitrate and sample rate. The rate is the same in
    // all of them, Opus works at 48 kHz whatever the bitrate
    settings_section_icon(icon_e::mic, fan::tr("SENT QUALITY"));
    settings_group_begin();
    struct preset_t {
      const char* name;
      int bitrate;
    };
    auto quality_row = [&](const char* label, const char* id, int& bitrate, std::initializer_list<preset_t> presets, const char* tip) {
      auto text = [](const char* name, int bits) {
        return std::string(fan::tr(name)) + "  -  " + std::to_string(bits / 1000) + " kbps, " +
          std::to_string(fan::audio::stream_sample_rate / 1000) + " kHz";
      };
      bool changed = false;
      gui::settings_row(label, [&] {
        const char* name = "Custom"; // set by hand in the config file
        for (const auto& preset : presets) {
          if (preset.bitrate == bitrate) {
            name = preset.name;
          }
        }
        bool open = gui::begin_combo(id, text(name, bitrate));
        if (!open && gui::is_item_hovered()) {
          gui::set_tooltip(tip);
        }
        if (open) {
          for (const auto& preset : presets) {
            if (gui::selectable(text(preset.name, preset.bitrate), preset.bitrate == bitrate)) {
              bitrate = preset.bitrate;
              changed = true;
            }
          }
          gui::end_combo();
        }
      });
      return changed;
    };
    if (quality_row(fan::tr("Voice"), "##voice_quality", stream_settings.voice_bitrate,
      {{"Low", 32000}, {"Normal", 64000}, {"High", 96000}, {"Very high", 128000}},
      fan::tr("How your microphone sounds to the others. Low for a slow upload, high for music through the microphone"))) {
      save_voice_settings();
    }
    if (quality_row(fan::tr("Stream sound"), "##share_quality", stream_settings.share_bitrate,
      {{"Low", 96000}, {"Normal", 128000}, {"High", 192000}, {"Very high", 256000}},
      fan::tr("How the sound you share with your screen sounds to the viewers"))) {
      save_audio_settings();
    }
    settings_group_end();

    settings_section_icon(icon_e::speaker, fan::tr("OUTPUT"));
    settings_group_begin();
    device_row(fan::tr("Speakers"), "##voice_output", 1, stream_settings.voice_output, stream_settings.voice_output_name);
    if (voice_chat.mixer_failed) {
      settings_hint(fan::tr("Could not open the speakers"));
    }
    gui::settings_row(fan::tr("Volume"), [&] {
      if (gui::icon_button("##mute_voice_volume",
        stream_settings.voice_volume > 0.f ? icon_e::speaker : icon_e::speaker_muted,
        stream_settings.voice_volume > 0.f ? fan::tr("Mute") : fan::tr("Unmute"))) {
        toggle_volume(&stream_settings.voice_volume, premute_voice_volume);
        save_voice_settings();
      }
      gui::same_line();
      percent_slider("##voice_volume", &stream_settings.voice_volume);
      if (gui::is_item_deactivated_after_edit()) {
        save_voice_settings();
      }
    });
    // message, join and leave sounds. Letting go plays one, to hear the new level
    gui::settings_row(fan::tr("Notification sounds"), [&] {
      if (gui::icon_button("##mute_notify_volume",
        stream_settings.notify_volume > 0.f ? icon_e::speaker : icon_e::speaker_muted,
        stream_settings.notify_volume > 0.f ? fan::tr("Mute") : fan::tr("Unmute"))) {
        toggle_volume(&stream_settings.notify_volume, premute_notify_volume);
        save_voice_settings();
      }
      gui::same_line();
      percent_slider("##notify_volume", &stream_settings.notify_volume);
      if (gui::is_item_deactivated_after_edit()) {
        save_voice_settings();
        notify_sounds.request(notify_sounds_t::message);
      }
    });
    settings_group_end();
  }

void render_thread_t::ecps_gui_t::add_voice_keybinds() {
    auto& actions = owner->engine.get_input_action();
    // a saved binding, even an emptied one, wins over the default
    if (!actions.exists(action_toggle_mute)) {
      actions.add_keycombo({fan::key_left_control, fan::key_left_shift, fan::key_m}, action_toggle_mute);
    }
    if (!actions.exists(action_toggle_deafen)) {
      actions.add_keycombo({fan::key_left_control, fan::key_left_shift, fan::key_d}, action_toggle_deafen);
    }
    if (!actions.exists(action_push_to_talk)) {
      actions.add_empty_keybind(action_push_to_talk);
    }
  }

std::string render_thread_t::ecps_gui_t::voice_key_text(const char* action) {
    auto& actions = owner->engine.get_input_action();
    // the key type through the map, not by its name: clang doesn't see fan::window::input_action_t from here
    // (import fan doesn't bring in its module), MSVC does
    using key_t = typename std::remove_cvref_t<decltype(actions.input_actions)>::key_type;
    auto found = actions.input_actions.find(key_t(action));
    if (found != actions.input_actions.end()) {
      for (const auto& chord : found->second.keybinds) {
        if (!chord.empty() && !chord[0].empty()) {
          return actions.combo_to_string(chord[0]);
        }
      }
    }
    return fan::tr("none, set one in Settings > Keybinds");
  }

void render_thread_t::ecps_gui_t::toggle_mic_mute() {
    voice_chat.muted.store(!voice_chat.muted.load());
    save_server_voice(voice_chat.is_active());
  }

void render_thread_t::ecps_gui_t::toggle_audio_volume() {
    toggle_volume(&stream_settings.audio_volume, premute_audio_volume);
    save_audio_settings();
  }

void render_thread_t::ecps_gui_t::toggle_deafen() {
    voice_chat.deafened.store(!voice_chat.deafened.load());
    save_server_voice(voice_chat.is_active());
  }

void render_thread_t::ecps_gui_t::update_voice_keys() {
    if (!voice_keys_added) {
      add_voice_keybinds();
      voice_keys_added = true;
    }
    {
      auto* settings = fan_settings_menu();
      bool capturing = settings && settings->keybind_menu.is_capturing();
      voice_chat.talk_key_down.store(stream_settings.voice_push_to_talk && !capturing &&
        owner->engine.get_input_action().is_down(action_push_to_talk));
    }
    if (gui::get_io().WantTextInput) {
      return;
    }
    if (auto* settings = fan_settings_menu(); settings && settings->keybind_menu.is_capturing()) {
      return;
    }
    if (!voice_chat.is_active()) {
      return;
    }
    if (owner->engine.is_active(action_toggle_mute)) {
      toggle_mic_mute();
    }
    if (owner->engine.is_active(action_toggle_deafen)) {
      toggle_deafen();
    }
  }

void render_thread_t::ecps_gui_t::toggle_user_mute(std::uint32_t session, const std::string& name) {
    f32_t now = user_volume(name);
    f32_t next = 0.f;
    if (now <= 0.f) {
      auto it = premute_user_volumes.find(name);
      next = it != premute_user_volumes.end() && it->second > 0.f ? it->second : 1.f;
    }
    else {
      premute_user_volumes[name] = now;
    }
    voice_user_volumes[name] = next;
    voice_chat.set_user_volume(session, next);
    save_voice_settings();
  }

f32_t render_thread_t::ecps_gui_t::user_volume(const std::string& name) const {
    auto it = voice_user_volumes.find(name);
    return it == voice_user_volumes.end() ? 1.f : it->second;
  }

void render_thread_t::ecps_gui_t::set_user_volume(const std::string& name, f32_t volume) {
    voice_user_volumes[name] = volume;
    voice_chat.set_user_volume(volume_user_session, volume);
    save_voice_settings();
  }

void render_thread_t::ecps_gui_t::render_user_volume_popup() {
    if (!gui::begin_popup("##user_volume")) {
      remove_user_asked = false;
      return;
    }
    // who it is, then their voice on one line: mute, how loud, back to 100%
    f32_t picture = gui::get_font_size() * 2.2f;
    fan::vec2 head = gui::get_cursor_pos();
    if (render_avatar("##menu_avatar", ecps_backend.profile_of_session(volume_user_session), volume_user_name, picture, false)) {
      open_profile(0, volume_user_session, true, volume_user_name, false);
    }
    gui::set_cursor_pos(head + fan::vec2(picture + 10.f, (picture - gui::get_font_size() * 1.1f) * 0.5f));
    gui::title(volume_user_name, 1.1f);
    gui::set_cursor_pos(head + fan::vec2(0.f, picture + 8.f));
    gui::text_disabled(fan::tr("Voice volume"));
    bool muted = user_volume(volume_user_name) <= 0.f;
    if (gui::icon_button("##mute_user_volume", muted ? icon_e::speaker_muted : icon_e::speaker, muted ? fan::tr("Unmute") : fan::tr("Mute"), 0.f,
      muted ? icon_style_e::danger : icon_style_e::plain)) {
      toggle_user_mute(volume_user_session, volume_user_name);
      volume_user_value = user_volume(volume_user_name);
    }
    gui::same_line(0, 6.f);
    // heard while dragging, saved when let go
    gui::push_item_width(gui::get_font_size() * 11.f);
    if (percent_slider("##user_volume_slider", &volume_user_value)) {
      voice_chat.set_user_volume(volume_user_session, volume_user_value);
    }
    gui::pop_item_width();
    if (gui::is_item_deactivated_after_edit()) {
      set_user_volume(volume_user_name, volume_user_value);
    }
    gui::same_line(0, 6.f);
    if (gui::icon_button("##reset_user_volume", icon_e::refresh, fan::tr("Reset"))) {
      volume_user_value = 1.f;
      set_user_volume(volume_user_name, 1.f);
    }
    // what the row's buttons do, here too
    if (ecps_backend.is_channel_joined(selected_channel_id)) {
      gui::separator();
      auto sharing = ecps_backend.streamers_of(selected_channel_id);
      if (std::find(sharing.begin(), sharing.end(), volume_user_session) != sharing.end() && gui::menu_item(fan::tr("Watch"))) {
        set_watch(selected_channel_id, volume_user_session);
        window_handler.main_tab = 1;
      }
      if (gui::menu_item(fan::tr("Send a file"))) {
        ecps_backend_t::Protocol_SessionID_t peer{};
        peer.i = (decltype(peer.i))volume_user_session;
        send_file_dialog(selected_channel_id, peer);
      }
      if (ecps_backend.is_hosting_channel(selected_channel_id) && volume_user_session != (std::uint32_t)ecps_backend.session_id.i) {
        gui::separator();
        if (!remove_user_asked) {
          remove_user_asked = gui::button(fan::tr("Remove from channel"));
        }
        else {
          gui::text_disabled(fan::tr("They can't come back for ten minutes"));
          if (gui::danger_button(fan::tr("Remove##remove_user_yes"))) {
            backend_queue([channel_id = selected_channel_id, session = volume_user_session]() -> fan::event::task_t {
              if (auto removed = co_await ecps_expected(ecps_backend.remove_session(channel_id, session)); !removed) {
                fan::print("Failed to remove the user: " + removed.error());
                gui::notify("Could not remove them from the channel", gui::notice_e::problem, removed.error());
              }
              else {
                gui::notify("Removed from the channel", gui::notice_e::done);
              }
            });
            gui::close_current_popup();
          }
          gui::same_line();
          if (gui::button(fan::tr("Cancel##remove_user_no"))) {
            remove_user_asked = false;
          }
        }
      }
    }
    gui::end_popup();
  }

std::string render_thread_t::ecps_gui_t::server_voice_key() const {
    return ecps_backend.ip + ":" + std::to_string(ecps_backend.port);
  }

void render_thread_t::ecps_gui_t::save_server_voice(bool on) {
    if (ecps_backend.ip.empty()) {
      return;
    }
    fan::json servers = config.contains("voice_servers") && config["voice_servers"].is_object() ? config["voice_servers"] : fan::json::object();
    servers[server_voice_key()] = {{"on", on}, {"muted", voice_chat.muted.load()}, {"deafened", voice_chat.deafened.load()}};
    write_to_config("voice_servers", servers);
  }

bool render_thread_t::ecps_gui_t::voice_was_on() {
    if (!config.contains("voice_servers") || !config["voice_servers"].is_object() || !config["voice_servers"].contains(server_voice_key())) {
      return false;
    }
    fan::json saved = config["voice_servers"][server_voice_key()];
    return saved.is_object() && saved.value("on", false) && !saved.value("muted", false);
  }

bool render_thread_t::ecps_gui_t::voice_shown_on(ecps_backend_t::Protocol_ChannelID_t channel_id) const {
    if (voice_chat.is_wanted(channel_id)) {
      return true;
    }
    // update_server_voice had its turn: off is off
    if (voice_restored_session == ecps_backend.connection_serial.load() + 1 && voice_restored_channel == (int)channel_id.i) {
      return false;
    }
    if (!config.contains("voice_servers") || !config["voice_servers"].is_object() || !config["voice_servers"].contains(server_voice_key())) {
      return false;
    }
    const fan::json& saved = config["voice_servers"][server_voice_key()];
    return saved.is_object() && saved.value("on", false);
  }

void render_thread_t::ecps_gui_t::update_server_voice() {
    auto now = std::chrono::steady_clock::now();
    if (now < next_voice_restore || joins_beside) {
      return;
    }
    std::uint32_t session = ecps_backend.connection_serial.load() + 1;
    // on a new connection (an update, a server that restarted) voice is back as soon as the channel is
    next_voice_restore = now + std::chrono::milliseconds(voice_restored_session == session ? 1000 : 50);
    // the open channel, or the one joined at start (auto join does not always open it)
    auto channel_id = selected_channel_id;
    if (!ecps_backend.is_channel_joined(channel_id) && !ecps_backend.channel_info.empty()) {
      channel_id = ecps_backend.channel_info.front().channel_id;
    }
    if (!ecps_backend.connected || !ecps_backend.is_channel_joined(channel_id) || !ecps_backend.voice_known(channel_id)) {
      return;
    }
    // once per channel and connection: turning it off by hand stays off, coming back after a reconnect turns it on
    if (voice_restored_session == session && voice_restored_channel == (int)channel_id.i) {
      return;
    }
    voice_restored_session = session;
    voice_restored_channel = (int)channel_id.i;
    if (!config.contains("voice_servers") || !config["voice_servers"].is_object() || !config["voice_servers"].contains(server_voice_key())) {
      return;
    }
    fan::json saved = config["voice_servers"][server_voice_key()];
    if (!saved.is_object() || !saved.value("on", false) || voice_chat.is_wanted(channel_id)) {
      return;
    }
    voice_chat.muted.store(saved.value("muted", false));
    voice_chat.deafened.store(saved.value("deafened", false));
    voice_chat.join(channel_id);
    fan::print("voice chat: on again, as it was left on this server");
  }

void render_thread_t::ecps_gui_t::save_voice_settings() {
    fan::json voice;
    voice["device"] = stream_settings.voice_device;
    voice["output"] = stream_settings.voice_output;
    voice["device_name"] = stream_settings.voice_device_name;
    voice["output_name"] = stream_settings.voice_output_name;
    voice["gain"] = stream_settings.voice_gain;
    voice["threshold"] = stream_settings.voice_threshold;
    voice["volume"] = stream_settings.voice_volume;
    voice["notify_volume"] = stream_settings.notify_volume;
    voice["echo_cancel"] = stream_settings.voice_echo_cancel;
    voice["noise_suppress"] = stream_settings.voice_noise_suppress;
    voice["normalize"] = stream_settings.voice_normalize;
    voice["push_to_talk"] = stream_settings.voice_push_to_talk;
    voice["bitrate"] = stream_settings.voice_bitrate;
    fan::json users = fan::json::object();
    for (const auto& [name, volume] : voice_user_volumes) {
      users[name] = volume;
    }
    voice["user_volumes"] = users;
    write_to_config("voice", voice);
  }

void render_thread_t::ecps_gui_t::save_audio_settings() {
    fan::json audio;
    audio["share"] = stream_settings.share_audio;
    audio["bitrate"] = stream_settings.share_bitrate;
    audio["play"] = stream_settings.play_audio;
    audio["volume"] = stream_settings.audio_volume;
    audio["level"] = stream_settings.audio_level;
    audio["device"] = stream_settings.audio_device;
    fan::json devices = fan::json::object();
    for (const auto& [id, settings] : stream_settings.audio_devices) {
      devices[id] = {{"gain", settings.gain}, {"exclude_discord", settings.exclude_discord}};
    }
    audio["devices"] = devices;
    write_to_config("audio", audio);
  }

// ---- gui/audio.h

auto render_thread_t::ecps_gui_t::refresh_loopback_devices(bool force) -> const std::vector<fan::audio::loopback_device_t>& {
    auto now = std::chrono::steady_clock::now();
    if (force || loopback_devices.empty() || now - loopback_devices_listed > std::chrono::seconds(10)) {
      loopback_devices = fan::audio::get_loopback_devices();
      loopback_devices_listed = now;
    }
    return loopback_devices;
  }

std::uint32_t render_thread_t::ecps_gui_t::shared_window_pid() {
#if defined(_WIN32)
    auto* rt = get_render_thread();
    std::uintptr_t handle = rt ? rt->screen_encoder.mdscr.target_window.load() : 0;
    DWORD pid = 0;
    if (handle) {
      GetWindowThreadProcessId((HWND)handle, &pid);
    }
    return pid;
#else
    return 0;
#endif
  }

auto render_thread_t::ecps_gui_t::get_capture_options() -> fan::audio::loopback_capture_t::options_t {
    auto& settings = stream_settings.audio_devices[stream_settings.audio_device];
    bool can_process = fan::audio::loopback_capture_t::can_exclude_processes();
    std::string device_id = stream_settings.audio_device;
    std::uint32_t only_pid = can_process ? shared_window_pid() : 0;
    bool exclude = settings.exclude_discord && can_process && device_id.empty() && !only_pid;
    if (exclude && stream_settings.share_audio) {
      if (std::string sonar = find_sonar_gaming(); !sonar.empty()) {
        device_id = std::move(sonar);
        exclude = false;
      }
    }
    // While this program plays sound itself (the voice chat, a watched stream's sound), that is left out instead
    // of Discord: one recording can leave out one program only. Recorded, the others heard their own voices back,
    // and with two people sharing sound each one's playback went round between them as an echo and static
    bool plays_sound = ecps_backend.voice_joined.load() || audio_share.play_enabled.load(std::memory_order_relaxed);
    bool exclude_self = can_process && device_id.empty() && !only_pid && plays_sound;
    return {
      .device_id = device_id,
      .exclude_discord = exclude && !exclude_self,
      .exclude_self = exclude_self,
      .only_pid = only_pid,
      .gain = settings.gain,
    };
  }

auto render_thread_t::ecps_gui_t::get_voice_settings() -> voice_chat_t::settings_t {
    return {
      .device = stream_settings.voice_device,
      .gain = stream_settings.voice_gain,
      .threshold = stream_settings.voice_threshold,
      .volume = stream_settings.voice_volume,
      .output_device = stream_settings.voice_output,
      .echo_cancel = stream_settings.voice_echo_cancel,
      .noise_suppress = stream_settings.voice_noise_suppress,
      .normalize = stream_settings.voice_normalize,
      .push_to_talk = stream_settings.voice_push_to_talk,
      .bitrate = stream_settings.voice_bitrate,
    };
  }