  void render_camera_source();

  void render_camera_tab();

  std::vector<fan::graphics::camera_device_t> camera_devices;
  bool camera_combo_open = false;
  bool camera_devices_asked = false;
  std::uint32_t camera_devices_version = 0;
