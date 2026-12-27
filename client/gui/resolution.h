// Part of ecps_gui_t, included inside the struct by gui.h: the aspect and resolution choices.

  struct resolution_gui_controls_t {
    int selected_aspect_ratio = 4;
    int selected_resolution = 0;

    uint32_t last_applied_width = 0;
    uint32_t last_applied_height = 0;

    void render_resolution_controls(bool with_aspect = true);

    // the aspect row alone, for the Advanced fold under the resolution it filters
    void render_aspect_control() {
      render_aspect_row();
    }

    // a stream preset sets a fixed size: the same path the Resolution row takes, so the dropdown follows it
    void apply_preset_resolution(int width, int height);

  private:
    void render_aspect_row();

    std::vector<resolution_system_t::resolution_t> get_filtered_resolutions();

    void sync_dropdown_to_current_resolution(uint32_t current_width, uint32_t current_height);

    void apply_closest_resolution(uint32_t current_height);

    void apply_resolution(const resolution_system_t::resolution_t& resolution);
  }resolution_controls;

#undef This
#define This this
