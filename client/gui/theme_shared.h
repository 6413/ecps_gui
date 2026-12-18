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
  // 0: ECPS's own glass look. 1 Lantern: neutral charcoal glass with thin light borders, light grey for what is
  // chosen, the accent only on switches, rounder shapes, Segoe UI and a Lucida Console log font (Windows)
  int style = 0;
};

} // namespace ecps_theme
