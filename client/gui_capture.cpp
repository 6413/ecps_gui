// What is shared and how: preview, camera, resolution, presets, codec (gui/capture_preview.h, camera.h, resolution.h, stream_presets.h, video_choice.h)
#include "gui_std.h" // precompiled, first
#include "ecps_app.h"

// ---- gui/resolution.h

void render_thread_t::ecps_gui_t::resolution_gui_controls_t::render_resolution_controls(bool with_aspect) {
      auto* rt = render_thread_ptr.load(std::memory_order_acquire);
      uint32_t current_width = 0, current_height = 0;
      if (rt) {
        current_width = rt->screen_encoder.config_.width;
        current_height = rt->screen_encoder.config_.height;
      }

      if (current_width != last_applied_width || current_height != last_applied_height) {
        sync_dropdown_to_current_resolution(current_width, current_height);
        last_applied_width = current_width;
        last_applied_height = current_height;
      }

      if (with_aspect) {
        render_aspect_row();
      }

      std::vector<resolution_system_t::resolution_t> available_resolutions = get_filtered_resolutions();

      std::vector<std::string> res_strings;
      std::vector<const char*> res_cstrings;

      bool found_current = false;
      for (int i = 0; i < available_resolutions.size(); i++) {
        const auto& res = available_resolutions[i];
        res_strings.push_back(res.name + " (" + fan::tr(res.category) + ")");

        if (res.width == current_width && res.height == current_height) {
          selected_resolution = i;
          found_current = true;
        }
      }

      if (!found_current && current_width > 0 && current_height > 0) {
        resolution_system_t::resolution_t current_res;
        current_res.width = current_width;
        current_res.height = current_height;
        current_res.name = std::to_string(current_width) + "x" + std::to_string(current_height);
        current_res.category = "Current";

        available_resolutions.insert(available_resolutions.begin(), current_res);
        res_strings.insert(res_strings.begin(), current_res.name + " (" + fan::tr(current_res.category) + ")");
        selected_resolution = 0;
      }

      for (const auto& str : res_strings) {
        res_cstrings.push_back(str.c_str());
      }

      // closed it shows just the size ("1280x720"), the open list also says what it is ("HD/720p"): the whole text
      // was cut off in a narrow settings panel
      gui::settings_row(fan::tr("Resolution"), [&] {
        bool valid = selected_resolution >= 0 && selected_resolution < (int)available_resolutions.size();
        std::string preview = valid ? available_resolutions[selected_resolution].name : std::string();
        if (gui::begin_combo("##resolution", preview.c_str())) {
          for (int i = 0; i < (int)res_cstrings.size(); ++i) {
            gui::push_id(i);
            if (gui::selectable(res_cstrings[i], i == selected_resolution)) {
              selected_resolution = i;
              custom_open = false;
              apply_resolution(available_resolutions[i]);
            }
            if (i == selected_resolution) {
              gui::set_item_default_focus();
            }
            gui::pop_id();
          }
          if (gui::selectable((std::string(fan::tr("Custom")) + "##custom_resolution").c_str(), custom_open)) {
            custom_open = true;
            custom_text = std::to_string(current_width) + "x" + std::to_string(current_height);
          }
          gui::end_combo();
        }
      });
      if (custom_open) {
        render_custom_row();
      }
    }

// A size of one's own, taken when the box is left or with enter. What can't be read as a size changes nothing
void render_thread_t::ecps_gui_t::resolution_gui_controls_t::render_custom_row() {
      gui::settings_row(fan::tr("Custom"), [&] {
        gui::input_text("##custom_resolution_size", &custom_text);
        if (!gui::is_item_deactivated_after_edit()) {
          return;
        }
        int numbers[2] = {}, count = 0;
        bool in_number = false;
        for (char c : custom_text) {
          bool digit = c >= '0' && c <= '9';
          if (digit && !in_number && ++count > 2) {
            return;
          }
          if (digit) {
            numbers[count - 1] = std::min(numbers[count - 1] * 10 + (c - '0'), 100000);
          }
          in_number = digit;
        }
        if (count != 2) {
          return;
        }
        // the limits a saved size has to be in (gui_session.cpp), and even: the encoders take no other
        int width = std::clamp(numbers[0], 160, 7680) & ~1, height = std::clamp(numbers[1], 120, 4320) & ~1;
        custom_text = std::to_string(width) + "x" + std::to_string(height);
        apply_preset_resolution(width, height);
      });
      settings_hint(fan::tr("Width x height, for example 1600x900"));
    }

void render_thread_t::ecps_gui_t::resolution_gui_controls_t::apply_preset_resolution(int width, int height) {
      resolution_system_t::resolution_t resolution;
      resolution.width = (std::uint32_t)width;
      resolution.height = (std::uint32_t)height;
      resolution.name = std::to_string(width) + "x" + std::to_string(height);
      resolution.category = "Preset";
      apply_resolution(resolution);
    }

void render_thread_t::ecps_gui_t::resolution_gui_controls_t::render_aspect_row() {
      auto* rt = render_thread_ptr.load(std::memory_order_acquire);
      if (!rt) {
        return;
      }
      uint32_t current_height = rt->screen_encoder.config_.height;
      auto aspect_options = rt->screen_encoder.resolution_manager.get_aspect_ratio_options();
      std::vector<std::string> aspect_strings;
      std::vector<const char*> aspect_cstrings;
      for (const auto& [name, ratio] : aspect_options) {
        aspect_strings.push_back(name);
      }
      for (const auto& str : aspect_strings) {
        aspect_cstrings.push_back(str.c_str());
      }
      gui::settings_row(fan::tr("Aspect"), [&] {
        if (gui::combo("##aspect_ratio", &selected_aspect_ratio, aspect_cstrings.data(), aspect_cstrings.size())) {
          apply_closest_resolution(current_height);
        }
      });
    }

auto render_thread_t::ecps_gui_t::resolution_gui_controls_t::get_filtered_resolutions() -> std::vector<resolution_system_t::resolution_t> {
      auto* rt = render_thread_ptr.load(std::memory_order_acquire);
      if (!rt) return {};
      if (selected_aspect_ratio == 4) {
        return rt->screen_encoder.resolution_manager.detected_info.matching_aspect_resolutions;
      }
      else {
        auto aspect_options = rt->screen_encoder.resolution_manager.get_aspect_ratio_options();
        f32_t selected_aspect = aspect_options[selected_aspect_ratio].second;
        return resolution_system_t::get_resolutions_by_aspect(selected_aspect, 0.01f);
      }
    }

void render_thread_t::ecps_gui_t::resolution_gui_controls_t::sync_dropdown_to_current_resolution(uint32_t current_width, uint32_t current_height) {
      if (current_width == 0 || current_height == 0) return;

      auto* rt = render_thread_ptr.load(std::memory_order_acquire);
      if (!rt) return;

      f32_t current_aspect = static_cast<f32_t>(current_width) / current_height;
      auto aspect_options = rt->screen_encoder.resolution_manager.get_aspect_ratio_options();

      // auto can match the same ratio as a named option, keep what the user picked
      if (std::abs(aspect_options[selected_aspect_ratio].second - current_aspect) >= 0.02f) {
        for (int i = 0; i < aspect_options.size(); i++) {
          if (std::abs(aspect_options[i].second - current_aspect) < 0.02f) {
            selected_aspect_ratio = i;
            break;
          }
        }
      }

      auto available_resolutions = get_filtered_resolutions();
      selected_resolution = 0;

      for (int i = 0; i < available_resolutions.size(); i++) {
        if (available_resolutions[i].width == current_width &&
          available_resolutions[i].height == current_height) {
          selected_resolution = i;
          break;
        }
      }
    }

void render_thread_t::ecps_gui_t::resolution_gui_controls_t::apply_closest_resolution(uint32_t current_height) {
      auto resolutions = get_filtered_resolutions();
      auto height_distance = [&](const auto& resolution) {
        return std::abs((int)resolution.height - (int)current_height);
      };
      auto closest = std::min_element(resolutions.begin(), resolutions.end(), [&](const auto& a, const auto& b) {
        return height_distance(a) < height_distance(b);
      });
      if (closest != resolutions.end()) {
        apply_resolution(*closest);
      }
    }

void render_thread_t::ecps_gui_t::resolution_gui_controls_t::apply_resolution(const resolution_system_t::resolution_t& resolution) {
      auto* rt = render_thread_ptr.load(std::memory_order_acquire);
      if (rt) {
        rt->screen_encoder.set_user_resolution(resolution.width, resolution.height);
        rt->screen_encoder.encode_write_flags |= codec_update_e::force_keyframe;

        if (!rt->ecps_gui.lossless && rt->ecps_gui.stream_settings.bitrate_mode == 0) {
          rt->screen_encoder.config_.bitrate = dynamic_config_t::get_adaptive_bitrate();
          {
            std::lock_guard<std::mutex> lock(rt->screen_encoder.mutex);
            rt->screen_encoder.update_flags |= codec_update_e::rate_control;
          }
        }

        last_applied_width = resolution.width;
        last_applied_height = resolution.height;
      }
    }

// ---- gui/capture_preview.h

void render_thread_t::ecps_gui_t::render_hdr_light() {
    auto* rt = get_render_thread();
    if (!rt) {
      return;
    }
    [this](auto& capture) {
      if constexpr (requires { capture.hdr_active; }) {
        apply_hdr_light(capture);
        if (!capture.hdr_active.load()) {
          return;
        }
        gui::settings_row(fan::tr("HDR light"), [&] {
          gui::slider("##hdr_brightness", &hdr_exposure, 0.2f, 2.f, gui::slider_flags_always_clamp);
          if (gui::is_item_hovered()) {
            gui::set_tooltip(fan::tr("How bright the HDR picture looks"));
          }
          if (gui::is_item_deactivated_after_edit()) {
            save_ui_config();
          }
        });
      }
    }(rt->screen_encoder.mdscr);
  }

bool render_thread_t::ecps_gui_t::capture_preview_due() {
    if (!capture_preview_wanted.load()) {
      return false;
    }
    auto now = std::chrono::steady_clock::now();
    if (now - capture_preview_at < std::chrono::milliseconds(1000 / std::clamp(preview_fps, 1, 60))) {
      return false;
    }
    capture_preview_at = now;
    return true;
  }

void render_thread_t::ecps_gui_t::store_capture_preview(const std::uint8_t* frame, std::int64_t width, std::int64_t height, std::int64_t line_size) {
    if (capture_preview_due()) {
      store_capture_preview_now(frame, width, height, line_size);
    }
  }

void render_thread_t::ecps_gui_t::store_capture_preview_now(const std::uint8_t* frame, std::int64_t width, std::int64_t height, std::int64_t line_size) {
    if (!frame || width < 16 || height < 16) {
      return;
    }
    if (line_size < width * 4) {
      line_size = width * 4;
    }
    // 1080p wide at most (a 1440p screen comes out 1920 x 1080, not halved to 720p), never bigger than the frame
    std::int64_t out_width = std::min<std::int64_t>(width, 1920);
    std::int64_t out_height = std::max<std::int64_t>(1, height * out_width / width);
    // each pixel averages 4 frame pixels spread over the area it covers: smooth enough for text, and a 4k frame
    // costs about as much as a small one (reading every pixel of it took long enough to slow the whole program)
    f64_t scale_x = (f64_t)width / out_width;
    f64_t scale_y = (f64_t)height / out_height;
    auto source_x = [&](std::int64_t x, f64_t at) { return std::min<std::int64_t>(width - 1, (std::int64_t)((x + at) * scale_x)) * 4; };
    auto source_y = [&](std::int64_t y, f64_t at) { return std::min<std::int64_t>(height - 1, (std::int64_t)((y + at) * scale_y)); };
    std::vector<std::uint8_t>& out = capture_preview_back;
    out.resize((std::size_t)(out_width * out_height * 4));
    for (std::int64_t y = 0; y < out_height; ++y) {
      const std::uint8_t* row_a = frame + source_y(y, 0.25) * line_size;
      const std::uint8_t* row_b = frame + source_y(y, 0.75) * line_size;
      std::uint8_t* to = &out[(std::size_t)(y * out_width * 4)];
      for (std::int64_t x = 0; x < out_width; ++x, to += 4) {
        std::int64_t xa = source_x(x, 0.25);
        std::int64_t xb = source_x(x, 0.75);
        std::uint32_t b = row_a[xa] + row_a[xb] + row_b[xa] + row_b[xb];
        std::uint32_t g = row_a[xa + 1] + row_a[xb + 1] + row_b[xa + 1] + row_b[xb + 1];
        std::uint32_t r = row_a[xa + 2] + row_a[xb + 2] + row_b[xa + 2] + row_b[xb + 2];
        // kept as sRGB: fan loads 4 channel pictures as sRGB textures and the GPU turns them linear when drawing.
        // Made linear here as well, the preview came out darker than the screen
        to[0] = (std::uint8_t)(r / 4);
        to[1] = (std::uint8_t)(g / 4);
        to[2] = (std::uint8_t)(b / 4);
        to[3] = 255;
      }
    }
    // the gui only waits for this swap, never for the work above
    {
      std::lock_guard<std::mutex> lock(capture_preview_mutex);
      capture_preview_pixels.swap(out);
      capture_preview_size = fan::vec2i((int)out_width, (int)out_height);
    }
    capture_preview_stamp_ms = steady_ms();
    capture_preview_seq.fetch_add(1);
  }

void render_thread_t::ecps_gui_t::render_preview_fps() {
    gui::settings_row(fan::tr("Preview fps"), [&] {
      static constexpr f32_t common[] = {5, 10, 15, 24, 30, 60};
      gui::slider("##preview_fps", &preview_fps, 1, 60, common, gui::slider_flags_always_clamp);
      if (gui::is_item_hovered()) {
        gui::set_tooltip(fan::tr("How often the preview updates (costs more)"));
      }
      if (gui::is_item_deactivated_after_edit()) {
        save_ui_config();
      }
    });
  }

bool render_thread_t::ecps_gui_t::draw_captured_preview() {
    capture_preview_width = std::max(128, (int)(gui::get_content_region_avail().x * preview_fraction));
    std::uint64_t seq = capture_preview_seq.load();
    std::unique_lock<std::mutex> lock(capture_preview_mutex, std::try_to_lock);
    if (seq != capture_preview_shown_seq && lock.owns_lock()) {
      if (!capture_preview_pixels.empty()) {
        fan::image::info_t image_info {capture_preview_pixels.data(), capture_preview_size, 4};
        if (capture_preview_image.valid()) {
          capture_preview_image.reload(image_info, smooth_image());
        }
        else {
          capture_preview_image = owner->engine.image_load(image_info, smooth_image());
        }
        capture_preview_shown_size = fan::vec2((f32_t)capture_preview_size.x, (f32_t)capture_preview_size.y);
      }
      capture_preview_shown_seq = seq;
    }
    if (!capture_preview_image.valid() || capture_preview_shown_size.x <= 0) {
      return false;
    }
    draw_resizable_preview(capture_preview_image, capture_preview_shown_size, true);
    return true;
  }

// ---- gui/camera.h

void render_thread_t::ecps_gui_t::render_camera_source() {
    if (gui::settings_switch(fan::tr("Share camera"), &stream_settings.share_camera, fan::tr("Show your camera instead of the screen"))) {
      save_ui_config();
      camera_devices = fan::graphics::get_camera_devices();
    }
    if (!stream_settings.share_camera) {
      return;
    }
    // also when it was left on: the list was never asked for then
    if (std::uint32_t version = fan::audio::devices_version(); !camera_devices_asked || version != camera_devices_version) {
      camera_devices_asked = true;
      camera_devices_version = version;
      camera_devices = fan::graphics::get_camera_devices();
    }
    std::string preview = camera_devices.empty() ? std::string(fan::tr("No camera found")) : camera_devices.front().name;
    for (const auto& device : camera_devices) {
      if (device.id == stream_settings.camera_device) {
        preview = device.name;
      }
    }
    bool open = false;
    gui::settings_row(fan::tr("Camera"), [&] {
      open = gui::begin_combo("##camera_device", preview);
      if (open) {
        if (!camera_combo_open) {
          camera_devices = fan::graphics::get_camera_devices();
        }
        for (const auto& device : camera_devices) {
          gui::push_id(device.id);
          if (gui::selectable(device.name, device.id == stream_settings.camera_device)) {
            stream_settings.camera_device = device.id;
            write_to_config("camera", fan::json{{"device", stream_settings.camera_device}});
          }
          gui::pop_id();
        }
        gui::end_combo();
      }
    });
    camera_combo_open = open;
  }

void render_thread_t::ecps_gui_t::render_camera_tab() {
    gui::push_style_var(gui::style_var_item_spacing, fan::vec2(8.f, settings_space(2.f)));
    gui::push_style_var(gui::style_var_frame_padding, fan::vec2(gui::get_style().FramePadding.x,
      std::max(gui::get_style().FramePadding.y, gui::get_font_size() * 0.22f)));
    gui::push_style_var(gui::style_var_frame_rounding, 5.f);
    settings_section_icon(icon_e::camera, fan::tr("CAMERA"));
    settings_group_begin();
    render_camera_source();
    settings_hint(stream_settings.share_camera
      ? fan::tr("The camera takes the screen's place while you share")
      : fan::tr("Turn it on to share your camera instead of the screen"));
    settings_group_end();
    gui::pop_style_var(3);
    gui::dummy(fan::vec2(0, 6.f));
  }

// ---- gui/video_choice.h

void render_thread_t::ecps_gui_t::apply_lossless() {
    if (auto* rt = get_render_thread()) {
      if (lossless) {
        video_codec = 1;
        sharp_text = true;
        rt->screen_encoder.config_.codec = codec_config_t::H265;
        rt->screen_encoder.config_.chroma_444 = true;
        rt->screen_encoder.config_.rate_control = codec_config_t::CRF;
        rt->screen_encoder.config_.crf_value = 0;
        rt->screen_encoder.config_.bitrate = 1000000000;
      }
      else {
        rt->screen_encoder.config_.chroma_444 = sharp_text;
        rt->screen_encoder.config_.rate_control = codec_config_t::CBR;
        rt->screen_encoder.config_.crf_value = 23;
        rt->screen_encoder.config_.bitrate = stream_settings.bitrate_mode == 1
          ? (int)(stream_settings.bitrate_mbps * 1000000)
          : (int)dynamic_config_t::get_adaptive_bitrate();
      }
      {
        std::lock_guard<std::mutex> lock(rt->screen_encoder.mutex);
        rt->screen_encoder.update_flags |= codec_update_e::codec;
      }
      rt->screen_encoder.encode_write_flags |= codec_update_e::force_keyframe;
    }
  }

void render_thread_t::ecps_gui_t::apply_codec_choice() {
    if (auto* rt = get_render_thread()) {
      rt->screen_encoder.config_.codec = (codec_config_t::codec_type_e)std::clamp(video_codec, 0, 2);
      rt->screen_encoder.config_.chroma_444 = sharp_text;
      {
        std::lock_guard<std::mutex> lock(rt->screen_encoder.mutex);
        rt->screen_encoder.update_flags |= codec_update_e::codec;
      }
      rt->screen_encoder.encode_write_flags |= codec_update_e::force_keyframe;
    }
  }

const std::vector<std::string>& render_thread_t::ecps_gui_t::gpu_encoders() {
    if (!gpu_encoders_found) {
      gpu_encoders_found = true;
      gpu_encoder_list = find_gpu_encoders(fan::graphics::screen_encode_t::get_encoders());
    }
    return gpu_encoder_list;
  }

void render_thread_t::ecps_gui_t::apply_encode_choice() {
    if (auto* rt = get_render_thread()) {
      rt->screen_encoder.config_.software_only = !encode_on_gpu;
      {
        std::lock_guard<std::mutex> lock(rt->screen_encoder.mutex);
        rt->screen_encoder.update_flags |= codec_update_e::codec;
      }
      rt->screen_encoder.encode_write_flags |= codec_update_e::force_keyframe;
    }
  }

void render_thread_t::ecps_gui_t::apply_decode_choice() {
    if (auto* rt = get_render_thread()) {
      rt->screen_decoder.decoder_.allow_hardware_ = decode_on_gpu;
      {
        std::lock_guard<std::mutex> lock(rt->screen_decoder.mutex);
        rt->screen_decoder.update_flags |= codec_update_e::codec;
      }
      request_idr_reset();
    }
  }

void render_thread_t::ecps_gui_t::apply_video_choice_once() {
    if (video_choice_applied) {
      return;
    }
    if (auto* rt = get_render_thread()) {
      rt->screen_encoder.config_.software_only = !encode_on_gpu;
      rt->screen_encoder.config_.codec = (codec_config_t::codec_type_e)std::clamp(video_codec, 0, 2);
      rt->screen_encoder.config_.chroma_444 = sharp_text;
      if (lossless) {
        video_codec = 1;
        sharp_text = true;
        rt->screen_encoder.config_.codec = codec_config_t::H265;
        rt->screen_encoder.config_.chroma_444 = true;
        rt->screen_encoder.config_.rate_control = codec_config_t::CRF;
        rt->screen_encoder.config_.crf_value = 0;
        rt->screen_encoder.config_.bitrate = 1000000000;
      }
      rt->screen_decoder.decoder_.allow_hardware_ = decode_on_gpu;
      video_choice_applied = true;
    }
  }

bool render_thread_t::ecps_gui_t::choice_pair(const char* id, bool* first, const char* first_label, const char* second_label,
    bool first_usable, const char* first_unusable_reason) {
    const char* labels[] = {first_label, second_label};
    int clicked = gui::segmented(id, labels, 2, *first ? 0 : 1, nullptr, first_usable ? -1 : 0, first_unusable_reason);
    if (clicked < 0) {
      return false;
    }
    *first = clicked == 0;
    return true;
  }

std::string render_thread_t::ecps_gui_t::join_names(const std::vector<std::string>& names) {
    std::string text;
    for (const auto& name : names) {
      // just the card's make: "NVIDIA", not "NVIDIA (h264_nvenc)"
      std::string make = name.substr(0, name.find(" ("));
      if (text.find(make) != std::string::npos) {
        continue;
      }
      text += (text.empty() ? "" : ", ") + make;
    }
    return text;
  }

void render_thread_t::ecps_gui_t::render_video_choice() {
    auto* rt = get_render_thread();
    if (!rt) {
      return;
    }
    settings_section_icon(icon_e::chip, fan::tr("VIDEO"));
    settings_group_begin();

    // GPU stays choosable even when none was found: the check can miss a driver, and the encoder falls back to the
    // CPU by itself when no GPU encoder opens. "In use" tells what it got
    const auto& gpus = gpu_encoders();
    bool gpu_encoding_found = !gpus.empty();
    gui::settings_row(fan::tr("Encode"), [&] {
      if (choice_pair("##encode_on", &encode_on_gpu, fan::tr("GPU"), fan::tr("CPU"), true, "")) {
        apply_encode_choice();
        save_ui_config();
      }
    });
    // H.264 plays everywhere. HEVC and AV1 look better for the same bitrate, the viewers' cards have to decode them
    static const char* names[] = {"H.264", "HEVC", "AV1"};
    static const char* tips[] = {
      fan::tr("Plays on every computer"),
      fan::tr("Sharper than H.264; viewers need a recent GPU"),
      fan::tr("Sharpest; viewers need AV1 (RTX 30+), you need RTX 40+ (else H.264)"),
    };
    gui::settings_row(fan::tr("Codec"), [&] {
      gui::begin_disabled(lossless);
      if (int clicked = gui::segmented("##codec", names, 3, video_codec, tips); clicked >= 0) {
        video_codec = clicked;
        apply_codec_choice();
        save_ui_config();
      }
      gui::end_disabled();
    });
    if (lossless) {
      settings_hint(fan::tr("Lossless uses HEVC 4:4:4"));
    }
    else {
      settings_hint(tips[video_codec]);
    }
    gui::begin_disabled(lossless);
    if (video_codec != 2 && gui::settings_switch(fan::tr("Sharp text"), &sharp_text,
      fan::tr("Keeps text sharp. Uses 25% more bitrate; needs HEVC 4:4:4 (RTX 20+)"))) {
      apply_codec_choice();
      save_ui_config();
    }
    gui::end_disabled();
    if (ecps_backend.is_streaming_to_any_channel()) {
      std::string used = rt->screen_encoder.encoder_.get_codec_name();
      std::string codec_name = used.find("av1") != std::string::npos ? "AV1"
        : (used.find("265") != std::string::npos || used.find("hevc") != std::string::npos) ? "HEVC" : "H.264";
      bool used_gpu = used.find("nvenc") != std::string::npos || used.find("amf") != std::string::npos ||
        used.find("qsv") != std::string::npos || used.find("_gpu") != std::string::npos;
      // the rows above already say both; a line only when the encoder fell back to something else
      // (no name: not open yet, the capture is still starting)
      if (!used.empty() && (codec_name != names[video_codec] || used_gpu != encode_on_gpu)) {
        const char* where = used.find("nvenc") != std::string::npos ? "NVIDIA GPU"
          : used.find("amf") != std::string::npos ? "AMD GPU"
          : used.find("qsv") != std::string::npos ? "Intel GPU" : fan::tr(used_gpu ? "GPU" : "CPU");
        settings_hint(fan::trf("Encoding {} on the {}", codec_name, where));
      }
    }
    else {
      settings_hint(gpu_encoding_found ? fan::trf("GPU: {}", join_names(gpus)) : std::string(fan::tr("No GPU encoder, using CPU")));
    }

    auto& decoder = rt->screen_decoder.decoder_;
    bool gpu_decoding_usable = decoder.has_hardware_support();
    gui::settings_row(fan::tr("Decode"), [&] {
      if (choice_pair("##decode_on", &decode_on_gpu, fan::tr("GPU"), fan::tr("CPU"), gpu_decoding_usable, fan::tr("No GPU video decoder opened on this computer"))) {
        apply_decode_choice();
        save_ui_config();
      }
    });
    if (ecps_backend.is_viewing_any_channel()) {
      settings_hint(fan::trf("Decoding on {}", std::string(decoder.using_hardware_ ? decoder.get_hardware_type_string() : fan::tr("CPU"))) +
        (rt->screen_decoder.zero_copy_active() ? fan::tr(" (zero copy)") : ""));
    }
    else if (!gpu_decoding_usable) {
      settings_hint(fan::tr("No GPU decoder, using CPU"));
    }
    settings_group_end();
  }

// ---- gui/stream_presets.h

int render_thread_t::ecps_gui_t::stream_preset_from_config(const fan::json& stream) {
    std::string name;
    if (stream.contains("preset_name") && stream["preset_name"].is_string()) {
      name = stream["preset_name"].get<std::string>();
    }
    else {
      static constexpr const char* old_order[] = {
        "Custom", "Low bandwidth", "Balanced", "High quality", "Sharp text", "AV1", "Lossless", "Performance"
      };
      int old_index = (int)stream.value("preset", 0);
      if (old_index > 0 && old_index < (int)std::size(old_order)) {
        name = old_order[old_index];
      }
    }
    for (int i = 1; i < stream_preset_count; ++i) {
      if (name == stream_presets[i].name) {
        return i;
      }
    }
    return 0;
  }

bool render_thread_t::ecps_gui_t::can_encode_444() {
    if (!encode_on_gpu) {
      return false;
    }
    for (const auto& name : gpu_encoders()) {
      if (name.find("nvenc") != std::string::npos) {
        return true;
      }
    }
    return false;
  }

fan::vec2i render_thread_t::ecps_gui_t::stream_source_size() {
    auto* rt = get_render_thread();
    if (!rt) {
      return {0, 0};
    }
    int x = (int)rt->screen_encoder.mdscr.Geometry.Resolution.x;
    int y = (int)rt->screen_encoder.mdscr.Geometry.Resolution.y;
    if (x < 160 || y < 120) {
      return {0, 0};
    }
    return {std::max(x, y), std::min(x, y)};
  }

fan::vec2i render_thread_t::ecps_gui_t::stream_preset_size(const stream_preset_t& preset, fan::vec2i source) {
    if (source.x <= 0 || source.y <= 0) {
      return {preset.width, preset.height};
    }
    f64_t scale = std::min(1.0, (f64_t)preset.height / source.y);
    int width = std::max(160, (int)std::lround(source.x * scale / 2.0) * 2);
    int height = std::max(120, (int)std::lround(source.y * scale / 2.0) * 2);
    return {width, height};
  }

void render_thread_t::ecps_gui_t::apply_preset_size(const stream_preset_t& preset) {
    fan::vec2i source = stream_source_size();
    fan::vec2i size = stream_preset_size(preset, source);
    resolution_controls.apply_preset_resolution(size.x, size.y);
    preset_sized_for = source;
  }

bool render_thread_t::ecps_gui_t::follow_preset_source() {
    if (stream_settings.preset <= 0 || stream_settings.preset >= stream_preset_count) {
      return false;
    }
    fan::vec2i source = stream_source_size();
    if (source.x <= 0 || source == preset_sized_for) {
      return false;
    }
    apply_preset_size(stream_presets[stream_settings.preset]);
    return true;
  }

void render_thread_t::ecps_gui_t::apply_stream_preset(int index) {
    index = std::clamp(index, 0, stream_preset_count - 1);
    stream_settings.preset = index;
    if (index > 0) {
      const auto& preset = stream_presets[index];
      video_codec = preset.codec;
      sharp_text = preset.sharp_text;
      lossless = preset.lossless;
      stream_settings.framerate = preset.fps;
      stream_settings.bitrate_mode = preset.bitrate_mode;
      stream_settings.use_adaptive_bitrate = preset.bitrate_mode == 0;
      stream_settings.bitrate_mbps = preset.bitrate_mbps;
      stream_settings.selected_scaling_quality = preset.scaling;
      if (auto* rt = get_render_thread()) {
        auto& encoder = rt->screen_encoder;
        apply_preset_size(preset);
        encoder.config_.frame_rate = preset.fps;
        {
          std::lock_guard<std::mutex> lock(encoder.mutex);
          encoder.update_flags |= codec_update_e::frame_rate;
        }
        encoder.update_scaling_quality(static_cast<codec_config_t::scaling_quality_e>(preset.scaling));
        // turns the old lossless off (or the new one on), then the codec choice sets the rest
        apply_lossless();
        if (!preset.lossless) {
          apply_codec_choice();
        }
        encoder.encode_write_flags |= codec_update_e::force_keyframe;
      }
      save_ui_config();
    }
    // kept at once, not after the usual second of quiet: picking a preset is a finished choice
    if (get_render_thread()) {
      save_stream_settings_now();
    }
  }

void render_thread_t::ecps_gui_t::render_stream_preset_row() {
    if (!get_render_thread()) {
      return;
    }
    bool has_444 = can_encode_444();
    int shown = std::clamp(stream_settings.preset, 0, stream_preset_count - 1);
    gui::settings_row(fan::tr("Preset"), [&] {
      if (gui::begin_combo("##stream_preset", fan::tr(stream_presets[shown].name))) {
        for (int i = 0; i < stream_preset_count; ++i) {
          const auto& preset = stream_presets[i];
          bool usable = !preset.sharp_text || has_444;
          gui::push_id(i);
          gui::begin_disabled(!usable);
          if (gui::selectable(fan::tr(preset.name), i == shown)) {
            apply_stream_preset(i);
          }
          gui::end_disabled();
          gui::pop_id();
          if (!usable && gui::is_item_hovered(gui::hovered_flags_allow_when_disabled)) {
            gui::set_tooltip(fan::tr("Needs an NVIDIA graphics card with GPU encoding on"));
          }
          if (i == shown) {
            gui::set_item_default_focus();
          }
        }
        gui::end_combo();
      }
    });
    shown = std::clamp(stream_settings.preset, 0, stream_preset_count - 1);
    // Custom needs no words: the rows below are what it is
    if (shown != 0 && stream_presets[shown].sharp_text && !has_444) {
      settings_warning(fan::tr("4:4:4 needs an NVIDIA card with GPU encoding: sent in normal colour"));
    }
    else if (shown != 0) {
      settings_hint(fan::tr(stream_presets[shown].tip));
    }
  }