// The top bar as its own component. It owns the drawing; state and helpers stay on Gui.
#pragma once

template <typename Gui>
struct top_bar_t {
  Gui& gui;
  explicit top_bar_t(Gui& owner) : gui(owner) {}
  // bottom right corner of the menu button in the bar, screen pixels. Negative until the bar is drawn
  fan::vec2 about_anchor = fan::vec2(-1.f, -1.f);

  void render_nav_bar(fan::vec2 area_pos, f32_t width, f32_t bar_height, f32_t y_offset, f32_t fade, bool overlay);

  // always: full screen, where the bar is never drawn otherwise
  void render_autohide_bar(fan::vec2 area_pos, fan::vec2 area_size, bool always = false);

  void render_top_bar();

  // the release notes as a list under each version, scrolling past max_height. In the About panel and in the
  // "Changes" window after an update
  static void render_release_notes(const std::vector<updater_t::release_notes_t>& changes, f32_t max_height);

  void render_about_popup();

  // what went wrong with the update on the clipboard, to paste it somewhere: the version, the error and the end of
  // ecps_update.log when there is one
  std::chrono::steady_clock::time_point update_error_copied_at{};
  void render_copy_update_error();

  void render_share_chips(f32_t room);

  void render_stream_stats_overlay();
};
