  void render_camera_source() {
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

  void render_camera_tab() {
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

  std::vector<fan::graphics::camera_device_t> camera_devices;
  bool camera_combo_open = false;
  bool camera_devices_asked = false;
  std::uint32_t camera_devices_version = 0;
