// The colours a theme is made of, shared by the desktop client and the web gui. fan::color must already be visible
// where this is included (both builds import fan first). The web gui has no settings file of its own: it keeps the
// values in localStorage, the client in config.json.
#pragma once

namespace ecps_theme {

struct theme_t {
  fan::color accent = fan::color(0.1f, 0.35f, 1.f, 1.f);
  // the backdrop's own colour, picked separately from the accent. Only its hue and how colourful it is count, how
  // light the backdrop is comes from the slider
  fan::color background = fan::color(0.0245f, 0.2f, 0.7f, 1.f);
  float background_brightness = 0.14f; // how light the backdrop is
  float panel_opacity = 0.72f;         // how see-through the panels and fields are
  float glow = 1.f;                    // how strong the soft lights in the backdrop are
  float contrast = 0.f;                // 0 normal, 1 high contrast: white text, solid panels, clear borders
  float people_opacity = 0.f;          // the box behind the people at the stream, 0 none
  // 0: ECPS's own glass look. 1 Lantern: neutral charcoal glass with thin light borders, light grey for what is
  // chosen, the accent only on switches, rounder shapes, Segoe UI and a Lucida Console log font (Windows)
  int style = 0;
};

// Lantern's colours and shapes (theme_t::style 1), the same in the desktop client and the web gui. Colours are in the
// gui's linear light. color(index, value) and var(index, value) set them the way the caller keeps its style; opacity
// is the panels' opacity, k the contrast. Returns the colour to fill each outer panel with
template <typename color_fn, typename var_fn>
inline fan::color apply_lantern(float opacity, float k, color_fn&& color, var_fn&& var) {
    auto shade = [](float v, float a = 1.f) { float l = std::pow(v, 2.2f); return fan::color(l, l, l, a); };
    color(gui::col_text, shade(0.93f));
    color(gui::col_text_disabled, shade(0.72f));
    // panels darker than the backdrop, as Lantern's sidebar over its blurred picture
    // drawn once per outer panel by the caller (returned), inner panels stay clear
    fan::color panel = shade(0.08f, std::clamp(opacity * 0.75f, 0.2f, 1.f));
    color(gui::col_child_bg, fan::color(0.f, 0.f, 0.f, 0.f));
    // (the gui blends in linear light: a panel at 0.75 over a dark picture hid it almost completely)
    color(gui::col_popup_bg, shade(0.1f, 0.97f));
    color(gui::col_border, fan::color(1.f, 1.f, 1.f, 0.11f + 0.6f * k));
    // fields sunk into the glass: darker than the panel, not lighter
    color(gui::col_frame_bg, shade(0.055f, 0.6f));
    color(gui::col_frame_bg_hovered, shade(0.1f, 0.72f));
    color(gui::col_frame_bg_active, shade(0.13f, 0.8f));
    color(gui::col_button, shade(0.2f, 0.55f));
    color(gui::col_button_hovered, shade(0.28f, 0.7f));
    color(gui::col_button_active, shade(0.36f, 0.85f));
    color(gui::col_header, shade(0.3f, 0.9f));
    color(gui::col_header_hovered, shade(0.24f, 0.85f));
    color(gui::col_header_active, shade(0.36f));
    color(gui::col_check_mark, shade(0.95f));
    color(gui::col_slider_grab, shade(0.85f));
    color(gui::col_slider_grab_active, shade(1.f));
    color(gui::col_tab, shade(0.12f, 0.7f));
    color(gui::col_tab_hovered, shade(0.22f));
    color(gui::col_tab_selected, shade(0.3f));
    color(gui::col_tab_selected_overline, shade(0.85f));
    color(gui::col_tab_dimmed, shade(0.12f, 0.7f));
    color(gui::col_tab_dimmed_selected, shade(0.22f));
    color(gui::col_separator, fan::color(1.f, 1.f, 1.f, 0.09f));
    color(gui::col_separator_hovered, shade(0.5f));
    color(gui::col_separator_active, shade(0.7f));
    color(gui::col_table_header_bg, shade(0.14f, 0.8f));
    color(gui::col_table_border_strong, fan::color(1.f, 1.f, 1.f, 0.1f));
    color(gui::col_table_border_light, fan::color(1.f, 1.f, 1.f, 0.06f));
    color(gui::col_scrollbar_grab, shade(0.3f, 0.8f));
    color(gui::col_scrollbar_grab_hovered, shade(0.4f));
    color(gui::col_scrollbar_grab_active, shade(0.5f));
    color(gui::col_menu_bar_bg, shade(0.08f));
    color(gui::col_title_bg, shade(0.08f));
    color(gui::col_title_bg_active, shade(0.11f));
    color(gui::col_text_link, shade(0.85f));
    color(gui::col_plot_lines, shade(0.8f));
    var(gui::style_var_frame_rounding, 9.f);
    var(gui::style_var_child_rounding, 16.f);
    var(gui::style_var_popup_rounding, 12.f);
    var(gui::style_var_tab_rounding, 9.f);
    var(gui::style_var_scrollbar_rounding, 9.f);
    var(gui::style_var_child_border_size, 1.f);
    var(gui::style_var_frame_border_size, 1.f);
    var(gui::style_var_popup_border_size, 1.f);
    return panel;
}

} // namespace ecps_theme
