// Theme implementation, out of line so a theme edit does not recompile the whole client.
#include "gui_std.h" // precompiled, first
#include <fan/stb/stb_image.h> // GIF frames, the implementation is in fan.graphics.stb
#include "ecps_system.h"
#include "ecps_app.h"

// the client's string tables, one per language (fan has its own for its widgets)
#include "lang/zh_CN.h"
#include "lang/fi.h"

// ---- ready backgrounds ------------------------------------------------------------------------------------
// Made here from numbers, no files: soft, already blurred pictures behind the glass. background_image holds
// "builtin:<name>" for one of these. Pixels are RGBA as they look on screen
namespace {
  struct builtin_background_t {
    const char* name;  // what background_image stores after "builtin:"
    const char* label; // the tooltip
  };
  constexpr builtin_background_t builtin_backgrounds[] = {
    {"glass", "Glass (Lantern)"},
    {"dusk", "Dusk"},
    {"aurora", "Aurora"},
    {"ember", "Ember"},
    {"slate", "Slate"},
  };

  f32_t builtin_hash(int x, int y, int seed) {
    std::uint32_t h = (std::uint32_t)x * 374761393u + (std::uint32_t)y * 668265263u + (std::uint32_t)seed * 2246822519u;
    h = (h ^ (h >> 13)) * 1274126177u;
    return (f32_t)((h ^ (h >> 16)) & 0xffffff) / (f32_t)0xffffff;
  }
  // smooth value noise, 0..1, six octaves: the finer ones give the full size pictures detail to keep when the blur
  // is low
  f32_t builtin_noise(f32_t x, f32_t y, int seed) {
    f32_t sum = 0.f, weight = 0.f, amplitude = 1.f;
    for (int octave = 0; octave < 6; ++octave) {
      int x0 = (int)std::floor(x), y0 = (int)std::floor(y);
      f32_t fx = x - x0, fy = y - y0;
      fx = fx * fx * (3.f - 2.f * fx);
      fy = fy * fy * (3.f - 2.f * fy);
      f32_t a = builtin_hash(x0, y0, seed + octave), b = builtin_hash(x0 + 1, y0, seed + octave);
      f32_t c = builtin_hash(x0, y0 + 1, seed + octave), d = builtin_hash(x0 + 1, y0 + 1, seed + octave);
      sum += amplitude * ((a + (b - a) * fx) + ((c + (d - c) * fx) - (a + (b - a) * fx)) * fy);
      weight += amplitude;
      amplitude *= 0.5f;
      x *= 2.f;
      y *= 2.f;
    }
    return sum / weight;
  }

  std::vector<std::uint8_t> make_builtin_background(std::string_view name, int w, int h, bool brighten) {
    std::vector<std::uint8_t> out((std::size_t)w * h * 4);
    struct rgb { f32_t r, g, b; };
    auto mix = [](rgb a, rgb b, f32_t t) { t = std::clamp(t, 0.f, 1.f); return rgb{a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t}; };
    // a soft round light: 1 at the centre, 0 at the radius (aspect kept)
    auto spot = [&](f32_t u, f32_t v, f32_t cx, f32_t cy, f32_t radius) {
      f32_t dx = (u - cx) * ((f32_t)w / h), dy = v - cy;
      f32_t t = std::max(0.f, 1.f - std::sqrt(dx * dx + dy * dy) / radius);
      return t * t * (3.f - 2.f * t);
    };
    for (int y = 0; y < h; ++y) {
      for (int x = 0; x < w; ++x) {
        f32_t u = (x + 0.5f) / w, v = (y + 0.5f) / h;
        f32_t n = builtin_noise(u * 3.f * w / h, v * 3.f, 7);
        rgb c{};
        if (name == "glass") {
          // Lantern's backdrop: a dark scene blurred to mist. Charcoal, cool grey haze, a pale light right of centre
          c = mix({36, 40, 48}, {16, 18, 22}, v);
          c = mix(c, {84, 92, 108}, n * n * 0.9f);
          c = mix(c, {150, 158, 176}, spot(u, v, 0.7f, 0.42f, 0.55f) * 0.6f);
          c = mix(c, {104, 112, 130}, spot(u, v, 0.18f, 0.2f, 0.45f) * 0.4f);
          c = mix(c, {10, 11, 14}, spot(u, v, 0.35f, 0.95f, 0.6f) * 0.45f);
        }
        else if (name == "dusk") {
          c = mix({28, 22, 58}, {10, 10, 24}, v);
          c = mix(c, {96, 52, 110}, n * n * 0.7f);
          c = mix(c, {230, 120, 80}, spot(u, v, 0.5f, 1.05f, 0.7f) * 0.55f);
        }
        else if (name == "aurora") {
          c = mix({8, 14, 22}, {4, 6, 10}, v);
          f32_t band = std::exp(-std::pow((v - 0.35f - 0.12f * std::sin(u * 6.f + n * 3.f)) / 0.12f, 2.f));
          c = mix(c, {40, 200, 150}, band * (0.35f + 0.5f * n));
          c = mix(c, {70, 90, 200}, spot(u, v, 0.8f, 0.15f, 0.5f) * 0.4f);
        }
        else if (name == "ember") {
          c = mix({20, 12, 10}, {8, 5, 5}, 1.f - v);
          c = mix(c, {70, 30, 20}, n * n * 0.8f);
          c = mix(c, {240, 120, 40}, spot(u, v, 0.3f, 0.9f, 0.6f) * 0.5f);
          c = mix(c, {200, 70, 30}, spot(u, v, 0.85f, 0.7f, 0.4f) * 0.35f);
        }
        else if (name == "slate") {
          c = mix({44, 46, 50}, {18, 19, 21}, v * 0.8f + u * 0.2f);
          c = mix(c, {70, 72, 78}, n * n * 0.6f);
        }
        else {
          return {};
        }
        // a little darker at the edges, as a lens
        f32_t edge = spot(u, v, 0.5f, 0.5f, 1.25f);
        f32_t dark = 0.7f + 0.3f * edge;
        c = rgb{c.r * dark, c.g * dark, c.b * dark};
        if (brighten) {
          // the look these numbers were tuned to: before, they went into a linear texture, which shows them lighter
          c = rgb{255.f * std::pow(c.r / 255.f, 1.f / 2.2f), 255.f * std::pow(c.g / 255.f, 1.f / 2.2f), 255.f * std::pow(c.b / 255.f, 1.f / 2.2f)};
        }
        dark = 1.f;
        // a little noise before rounding: dark smooth gradients in 8 bits showed as steps (bands) once stretched
        f32_t dither = builtin_hash(x, y, 99) - 0.5f;
        std::uint8_t* p = &out[((std::size_t)y * w + x) * 4];
        p[0] = (std::uint8_t)std::clamp((int)std::lround(c.r * dark + dither), 0, 255);
        p[1] = (std::uint8_t)std::clamp((int)std::lround(c.g * dark + dither), 0, 255);
        p[2] = (std::uint8_t)std::clamp((int)std::lround(c.b * dark + dither), 0, 255);
        p[3] = 255;
      }
    }
    return out;
  }

  // A picture blurred by amount (0 none, 1 frosted glass as the Lantern look): shrunk (each pixel a box average of
  // the ones it covers) to a width between its own (at most 1920) and 96, by amount on a log scale, then box blurred
  // three times and drawn stretched with smooth filtering. amount 0: false, the picture is used as it is
  bool blur_picture(const std::uint8_t* src, int w, int h, int c, f32_t amount, std::vector<std::uint8_t>& out, int& out_w, int& out_h) {
    if (amount <= 0.001f || w <= 0 || h <= 0 || c <= 0) {
      return false;
    }
    amount = std::min(amount, 1.f);
    f32_t widest = (f32_t)std::min(w, 1920);
    int sw = std::clamp((int)std::lround(std::exp(std::log(widest) * (1.f - amount) + std::log(96.f) * amount)), 1, w);
    int sh = std::max(1, (int)std::lround((f32_t)sw * h / w));
    // every second pixel is plenty for an average once the picture shrinks at least four times
    int step = w / sw >= 4 ? 2 : 1;
    std::vector<f32_t> small((std::size_t)sw * sh * c, 0.f);
    for (int y = 0; y < sh; ++y) {
      int y0 = y * h / sh, y1 = std::max(y0 + 1, (y + 1) * h / sh);
      for (int x = 0; x < sw; ++x) {
        int x0 = x * w / sw, x1 = std::max(x0 + 1, (x + 1) * w / sw);
        int count = 0;
        f32_t* dst = &small[((std::size_t)y * sw + x) * c];
        for (int yy = y0; yy < y1; yy += step) {
          for (int xx = x0; xx < x1; xx += step) {
            const std::uint8_t* s = &src[((std::size_t)yy * w + xx) * c];
            for (int k = 0; k < c; ++k) {
              dst[k] += s[k];
            }
            ++count;
          }
        }
        for (int k = 0; k < c; ++k) {
          dst[k] /= (f32_t)std::max(count, 1);
        }
      }
    }
    std::vector<f32_t> pass(small.size());
    for (int iteration = 0; iteration < 3; ++iteration) {
      for (int horizontal = 0; horizontal < 2; ++horizontal) {
        for (int y = 0; y < sh; ++y) {
          for (int x = 0; x < sw; ++x) {
            for (int k = 0; k < c; ++k) {
              f32_t sum = 0.f;
              for (int dd = -2; dd <= 2; ++dd) {
                int sx = horizontal ? std::clamp(x + dd, 0, sw - 1) : x;
                int sy = horizontal ? y : std::clamp(y + dd, 0, sh - 1);
                sum += small[((std::size_t)sy * sw + sx) * c + k];
              }
              pass[((std::size_t)y * sw + x) * c + k] = sum / 5.f;
            }
          }
        }
        small.swap(pass);
      }
    }
    out.resize(small.size());
    for (std::size_t i = 0; i < small.size(); ++i) {
      out[i] = (std::uint8_t)std::clamp((int)std::lround(small[i]), 0, 255);
    }
    out_w = sw;
    out_h = sh;
    return true;
  }
}

void render_thread_t::ecps_gui_t::apply_ui_language() {
    static bool tables_added = [] {
      fan::i18n::add_table("zh_CN", ecps_strings_zh_CN);
      fan::i18n::add_table("fi", ecps_strings_fi);
      return true;
    }();
    (void)tables_added;
    std::string code = ui_language;
    if (code.empty()) {
      // not picked yet: the system's language when there is a table for it
      std::string system = chat_translation_system_language();
      code = system == "zh" ? "zh_CN" : system == "fi" ? "fi" : "en";
    }
    // the fonts follow on the next frame: Chinese needs its characters added to them (fan::graphics::gui::new_frame)
    fan::i18n::set_language(code);
  }

void render_thread_t::ecps_gui_t::render_language_row() {
    // each language in its own words, so it can be found whatever is showing now. The fonts have Chinese characters
    // only while Chinese is chosen: until then it is named in letters every font has
    auto name_of = [](const fan::i18n::language_t& language) {
      return std::string_view(language.code) == "zh_CN" && !gui::has_glyph(0x7B80) ? "Chinese (Simplified)" : language.name;
    };
    gui::settings_row(fan::tr("Language"), [&] {
      std::string_view current = fan::i18n::language();
      const char* shown = "English";
      for (const auto& language : fan::i18n::languages) {
        if (current == language.code) {
          shown = name_of(language);
        }
      }
      if (gui::begin_combo("##ui_language", shown)) {
        for (const auto& language : fan::i18n::languages) {
          if (gui::selectable(name_of(language), current == language.code)) {
            ui_language = language.code;
            apply_ui_language();
            save_ui_config();
          }
        }
        gui::end_combo();
      }
    });
  }


void render_thread_t::ecps_gui_t::apply_backdrop_color() {
    if (backdrop_black) {
      owner->engine.set_clear_color(fan::color(0, 0, 0, 1));
      return;
    }
    fan::color shown = theme_background_display();
    owner->engine.set_clear_color(backdrop_linear ? fan::color(std::pow(shown.r, 2.2f), std::pow(shown.g, 2.2f), std::pow(shown.b, 2.2f), 1.f)
      : fan::color(shown.r, shown.g, shown.b, 1.f));
  }

void render_thread_t::ecps_gui_t::apply_theme() {
    accent_u32 = theme_pack(theme.accent);
    // a little lighter for what the mouse is over
    accent_hover_u32 = theme_pack(fan::color(theme.accent.r + (1.f - theme.accent.r) * 0.13f, theme.accent.g + (1.f - theme.accent.g) * 0.13f,
      theme.accent.b + (1.f - theme.accent.b) * 0.13f, 1.f));
    // the backdrop's colour as the gui draws it (linear)
    fan::color shown_bg = theme_background_display();
    fan::color bg(std::pow(shown_bg.r, 2.2f), std::pow(shown_bg.g, 2.2f), std::pow(shown_bg.b, 2.2f), 1.f);
    const fan::color& A = theme.accent;
    f32_t k = theme.contrast;
    auto mix = [](fan::color a, fan::color b, f32_t t) {
      return fan::color(a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t, 1.f);
    };
    auto scaled = [](fan::color c, f32_t s) { return fan::color(c.r * s, c.g * s, c.b * s, 1.f); };
    auto gray = [](f32_t v) { return fan::color(v, v, v, 1.f); };
    // what fan's widgets and the hand-drawn parts here draw with: everything from the accent and the backdrop, so a
    // theme reaches all of it. High contrast: darker surfaces, white text
    auto& p = gui::widget_palette;
    p.accent = accent_u32;
    p.accent_hover = accent_hover_u32;
    p.accent_text = theme_pack(mix(mix(A, gray(1.f), 0.4f), A, k));
    p.text = theme_pack(mix(gray(0.784f), gray(1.f), k));
    p.text_hot = 0xffffffffu;
    p.label = theme_pack(mix(fan::color(0.6f, 0.6f, 0.66f, 1.f), gray(0.9f), k));
    fan::color surface = mix(fan::color(bg.r * 3.f + A.r * 0.03f, bg.g * 3.f + A.g * 0.03f, bg.b * 3.f + A.b * 0.03f, 1.f), gray(0.f), k);
    p.surface = theme_pack(surface);
    p.surface_hover = theme_pack(mix(scaled(A, 0.22f), scaled(A, 0.32f), k));
    p.surface_held = theme_pack(scaled(A, 0.38f));
    p.accent_surface = theme_pack(mix(scaled(A, 0.16f), scaled(A, 0.22f), k));
    p.accent_surface_hover = theme_pack(mix(scaled(A, 0.29f), scaled(A, 0.4f), k));
    p.track = theme_pack(mix(gray(0.075f), gray(0.2f), k));
    p.track_hover = theme_pack(mix(gray(0.13f), gray(0.3f), k));
    bar_u32 = (theme_pack(mix(scaled(bg, 0.6f), gray(0.f), k)) & 0x00ffffffu) | (k > 0.5f ? 0xff000000u : 0xc8000000u);
    if (theme.style == 1) {
      // Lantern: neutral greys, titles in light grey instead of the accent, the accent left to the switches.
      // (Numbers as they look on screen, taken into the gui's linear space)
      auto shade = [&](f32_t v) { return gray(std::pow(v, 2.2f)); };
      p.accent_text = theme_pack(shade(0.84f));
      p.text = theme_pack(shade(0.9f));
      p.label = theme_pack(shade(0.78f));
      p.surface = theme_pack(shade(0.17f));
      p.surface_hover = theme_pack(shade(0.25f));
      p.surface_held = theme_pack(shade(0.32f));
      p.accent_surface = theme_pack(shade(0.22f));
      p.accent_surface_hover = theme_pack(shade(0.3f));
      p.track = theme_pack(shade(0.24f));
      p.track_hover = theme_pack(shade(0.3f));
      bar_u32 = (theme_pack(shade(0.07f)) & 0x00ffffffu) | 0xd8000000u;
      // what ECPS draws in the accent by itself (panel tabs, section headers, badges, lines, outlines) is light grey
      // here; the accent stays on fan's switches through the palette
      accent_u32 = theme_pack(shade(0.8f));
      accent_hover_u32 = theme_pack(shade(0.94f));
    }
    lantern_style = theme.style == 1;
    // Lantern's sliders show their value beside the bar, not on it
    gui::set_slider_value_beside(lantern_style);
    gui::set_switch_checkboxes(lantern_style);
    gui::set_soft_widgets(lantern_style);
    apply_animation_speed();
    apply_backdrop_color();
    apply_global_colors();
  }

void render_thread_t::ecps_gui_t::apply_theme_fonts() {
    static int applied = -1;
    if (applied == theme.style) {
      return;
    }
    auto* settings = fan_settings_menu();
    if (!settings) {
      return; // not made yet: tried again on the next frame
    }
    applied = theme.style;
    // ClearType-style text and how solid the letters are: the user's own settings in fan's interface settings, the
    // same in every theme
  #if defined(_WIN32)
    // the log font is Cascadia Mono, as Lantern's logs (measured against its screenshot); Windows 10 before 2022 has
    // none, Lucida Console then
    std::error_code cascadia_ec;
    static const char* mono = std::filesystem::exists("C:/Windows/Fonts/CascadiaMono.ttf", cascadia_ec)
      ? "C:/Windows/Fonts/CascadiaMono.ttf" : "C:/Windows/Fonts/lucon.ttf";
    static const char* wanted[3] = {"C:/Windows/Fonts/segoeui.ttf", "C:/Windows/Fonts/segoeuib.ttf", mono};
  #else
    // Segoe UI and Lucida Console are Windows' own: elsewhere the engine's fonts stay
    static const char* wanted[3] = {"", "", ""};
  #endif
    bool changed = false;
    for (int t = 0; t < 3; ++t) {
      if (wanted[t][0] == '\0') {
        continue;
      }
      std::string& path = settings->config.interface_.font_paths[t];
      std::error_code ec;
      bool same = !path.empty() && std::filesystem::path(path) == std::filesystem::path(wanted[t]);
      // Lucida Console was the Lantern log font before: also the theme's own, it is put back like the others
      bool earlier = t == 2 && !path.empty() && std::filesystem::path(path) == std::filesystem::path("C:/Windows/Fonts/lucon.ttf");
      if (theme.style != 1 && earlier) {
        same = true;
      }
      if (theme.style == 1) {
        if (!same && std::filesystem::exists(wanted[t], ec)) {
          path = wanted[t];
          gui::set_font_path((gui::font::type_t)t, path);
          changed = true;
        }
      }
      else if (same) {
        // back to the engine's own, only when the Lantern font is the one in use (not one picked by hand)
        path.clear();
        gui::set_font_path((gui::font::type_t)t, std::string());
        changed = true;
      }
    }
    if (changed) {
      gui::reload_fonts();
      settings->mark_dirty();
    }
  }

void render_thread_t::ecps_gui_t::apply_global_colors() {
    const fan::color& A = theme.accent;
    fan::color shown_bg = theme_background_display();
    fan::color bg(std::pow(shown_bg.r, 2.2f), std::pow(shown_bg.g, 2.2f), std::pow(shown_bg.b, 2.2f), 1.f);
    auto set = [](gui::col_t index, fan::color c) {
      gui::get_style().Colors[index] = c;
    };
    // the accent made darker as a whole: scaling its channels by different amounts turned other hues muddy
    fan::color blue_dim(A.r * 0.2f, A.g * 0.2f, A.b * 0.2f, 1.f);
    fan::color blue(A.r * 0.38f, A.g * 0.38f, A.b * 0.38f, 1.f);
    fan::color field_dim(bg.r * 3.f + A.r * 0.01f, bg.g * 3.f + A.g * 0.01f, bg.b * 3.f + A.b * 0.01f, std::max(theme.panel_opacity - 0.12f, 0.2f));
    set(gui::col_tab, field_dim);
    set(gui::col_tab_hovered, blue_dim);
    set(gui::col_tab_selected, blue);
    set(gui::col_tab_selected_overline, A);
    set(gui::col_tab_dimmed, field_dim);
    set(gui::col_tab_dimmed_selected, blue_dim);
    set(gui::col_menu_bar_bg, fan::color(bg.r * 1.6f, bg.g * 1.6f, bg.b * 1.6f, 1.f));
    set(gui::col_title_bg, fan::color(bg.r * 1.6f, bg.g * 1.6f, bg.b * 1.6f, 1.f));
    set(gui::col_title_bg_active, fan::color(bg.r * 2.2f, bg.g * 2.2f, bg.b * 2.2f, 1.f));
    if (theme.style == 1) {
      auto shade = [](f32_t v, f32_t a = 1.f) { f32_t l = std::pow(v, 2.2f); return fan::color(l, l, l, a); };
      set(gui::col_tab, shade(0.12f, 0.7f));
      set(gui::col_tab_hovered, shade(0.22f));
      set(gui::col_tab_selected, shade(0.3f));
      set(gui::col_tab_selected_overline, shade(0.85f));
      set(gui::col_tab_dimmed, shade(0.12f, 0.7f));
      set(gui::col_tab_dimmed_selected, shade(0.22f));
      set(gui::col_menu_bar_bg, shade(0.08f));
      set(gui::col_title_bg, shade(0.08f));
      set(gui::col_title_bg_active, shade(0.11f));
    }
  }

void render_thread_t::ecps_gui_t::save_theme() {
    fan::json saved = fan::json::object();
    fan::json accent = fan::json::array();
    accent.push_back((double)theme.accent.r);
    accent.push_back((double)theme.accent.g);
    accent.push_back((double)theme.accent.b);
    saved["accent"] = accent;
    saved["background_brightness"] = theme.background_brightness;
    fan::json background = fan::json::array();
    background.push_back((double)theme.background.r);
    background.push_back((double)theme.background.g);
    background.push_back((double)theme.background.b);
    saved["background"] = background;
    saved["panel_opacity"] = theme.panel_opacity;
    saved["glow"] = theme.glow;
    saved["contrast"] = theme.contrast;
    saved["people_opacity"] = theme.people_opacity;
    saved["style"] = theme.style;
    saved["background_image"] = background_image;
    saved["background_image_dim"] = background_image_dim;
    saved["background_blur"] = background_blur;
    saved["text_outline"] = text_outline;
    saved["text_outline_shadow"] = text_outline_shadow;
    saved["stream_bars_backdrop"] = stream_bars_backdrop;
    write_to_config("theme", saved);
  }

void render_thread_t::ecps_gui_t::save_saved_themes() {
    fan::json list = fan::json::array();
    for (const auto& entry : saved_themes) {
      list.push_back(entry.to_json());
    }
    write_to_config("saved_themes", list);
  }

void render_thread_t::ecps_gui_t::export_theme(const saved_theme_t& entry) {
    std::string name;
    for (char c : entry.name) {
      name += (unsigned char)c < 0x20 || std::string_view("<>:\"/\\|?*").find(c) != std::string_view::npos ? '_' : c;
    }
    fan::json j = entry.to_json();
    j["ecps_theme"] = 1;
    fan::graphics::save_file_named("json", name + ".json", "", [text = j.dump()](std::string_view target) {
      std::filesystem::path to = ecps_backend_t::file_fs_path(std::string(target));
      if (!to.has_extension()) {
        to += ".json";
      }
      std::ofstream out(to, std::ios::binary | std::ios::trunc);
      out << text;
      out.close();
      if (out) {
        gui::notify(fan::tr("Theme exported"), gui::notice_e::done, ecps_backend_t::file_utf8(to.filename()));
      }
      else {
        gui::notify(fan::tr("Could not save the theme"), gui::notice_e::problem);
      }
    });
  }

void render_thread_t::ecps_gui_t::take_picked_theme() {
    std::string path;
    {
      std::lock_guard<std::mutex> lock(picked_theme_mutex);
      path = std::exchange(picked_theme, std::string());
    }
    if (path.empty()) {
      return;
    }
    std::filesystem::path from = ecps_backend_t::file_fs_path(path);
    std::error_code error;
    auto size = std::filesystem::file_size(from, error);
    std::optional<saved_theme_t> read;
    if (!error && size <= 1024 * 1024) {
      std::ifstream in(from, std::ios::binary);
      std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
      auto j = ecps_parse_json(text);
      // from_json throws on a value of another kind
      try {
        if (j && j->is_object() && (j->contains("accent") || j->contains("background"))) {
          read = saved_theme_t::from_json(*j);
          if (!j->contains("name") || read->name.empty()) {
            read->name = ecps_backend_t::file_utf8(from.stem());
          }
        }
      }
      catch (...) {
        read.reset();
      }
    }
    if (!read) {
      gui::notify(fan::tr("That is not a theme file"), gui::notice_e::problem);
      return;
    }
    if (std::any_of(saved_themes.begin(), saved_themes.end(), [&](const auto& entry) { return entry.name == read->name; })) {
      theme_asked = std::move(read);
      gui::open_popup("##theme_asked");
      return;
    }
    saved_themes.push_back(*read);
    save_saved_themes();
    gui::notify(fan::tr("Theme imported"), gui::notice_e::done, read->name);
  }

void render_thread_t::ecps_gui_t::render_theme_asked() {
    if (!theme_asked) {
      return;
    }
    if (!gui::begin_popup("##theme_asked")) {
      theme_asked.reset(); // clicked away
      return;
    }
    gui::text(fan::trf("You already have a theme named {}", theme_asked->name));
    bool copy = gui::button(fan::tr("Make a copy##theme_copy"));
    gui::same_line(0, 6.f);
    bool replace = gui::button(fan::tr("Replace it##theme_replace"));
    gui::same_line(0, 6.f);
    bool cancel = gui::button(fan::tr("Cancel##theme_cancel"));
    auto named = [&](const std::string& name) {
      return std::find_if(saved_themes.begin(), saved_themes.end(), [&](const auto& entry) { return entry.name == name; });
    };
    if (copy) {
      std::string name;
      for (int n = 2; named(name = theme_asked->name + " (" + std::to_string(n) + ")") != saved_themes.end(); ++n) {}
      saved_themes.push_back({name, theme_asked->value});
    }
    else if (replace) {
      if (auto it = named(theme_asked->name); it != saved_themes.end()) {
        it->value = theme_asked->value;
      }
      else {
        saved_themes.push_back(*theme_asked);
      }
    }
    if (copy || replace) {
      save_saved_themes();
      gui::notify(fan::tr("Theme imported"), gui::notice_e::done, copy ? saved_themes.back().name : theme_asked->name);
    }
    if (copy || replace || cancel) {
      theme_asked.reset();
      gui::close_current_popup();
    }
    gui::end_popup();
  }

void render_thread_t::ecps_gui_t::load_saved_themes(const fan::json& saved) {
    saved_themes.clear();
    if (!saved.is_array()) {
      return;
    }
    for (const auto& entry : saved) {
      if (entry.is_object()) {
        saved_themes.push_back(saved_theme_t::from_json(entry));
      }
    }
  }

void render_thread_t::ecps_gui_t::load_theme(const fan::json& saved) {
    if (!saved.is_object()) {
      return;
    }
    if (saved.contains("accent") && saved["accent"].is_array() && saved["accent"].size() == 3) {
      theme.accent = fan::color(std::clamp((f32_t)saved["accent"][0].get<double>(), 0.f, 1.f),
        std::clamp((f32_t)saved["accent"][1].get<double>(), 0.f, 1.f), std::clamp((f32_t)saved["accent"][2].get<double>(), 0.f, 1.f), 1.f);
    }
    if (saved.contains("background") && saved["background"].is_array() && saved["background"].size() == 3) {
      theme.background = fan::color(std::clamp((f32_t)saved["background"][0].get<double>(), 0.f, 1.f),
        std::clamp((f32_t)saved["background"][1].get<double>(), 0.f, 1.f), std::clamp((f32_t)saved["background"][2].get<double>(), 0.f, 1.f), 1.f);
    }
    else {
      // a theme saved before the backdrop had a colour of its own: the accent's hue, as it was
      f32_t h, s, v;
      theme_rgb_to_hsv(std::pow(theme.accent.r, 1.f / 2.2f), std::pow(theme.accent.g, 1.f / 2.2f), std::pow(theme.accent.b, 1.f / 2.2f), h, s, v);
      fan::color shown = theme_hsv_to_rgb(h, std::clamp((f32_t)saved.value("background_tint", 0.64) * s, 0.f, 1.f), 1.f);
      theme.background = fan::color(std::pow(shown.r, 2.2f), std::pow(shown.g, 2.2f), std::pow(shown.b, 2.2f), 1.f);
    }
    theme.background_brightness = std::clamp((f32_t)saved.value("background_brightness", (double)theme.background_brightness), 0.02f, 0.4f);
    theme.panel_opacity = std::clamp((f32_t)saved.value("panel_opacity", (double)theme.panel_opacity), 0.3f, 1.f);
    theme.glow = std::clamp((f32_t)saved.value("glow", (double)theme.glow), 0.f, 1.5f);
    theme.contrast = std::clamp((f32_t)saved.value("contrast", (double)theme.contrast), 0.f, 1.f);
    theme.people_opacity = std::clamp((f32_t)saved.value("people_opacity", (double)theme.people_opacity), 0.f, 1.f);
    theme.style = std::clamp(saved.value("style", 0), 0, 1);
    background_image = saved.value("background_image", std::string());
    background_image_dim = std::clamp((f32_t)saved.value("background_image_dim", 0.35), 0.f, 0.9f);
    background_blur = std::min((f32_t)saved.value("background_blur", -1.0), 1.f);
    text_outline = saved.value("text_outline", false);
    text_outline_shadow = saved.value("text_outline_shadow", false);
    stream_bars_backdrop = saved.value("stream_bars_backdrop", false);
  }

void render_thread_t::ecps_gui_t::render_theme_tab() {
    gui::push_style_var(gui::style_var_item_spacing, fan::vec2(8.f, settings_space(2.f)));
    gui::push_style_var(gui::style_var_frame_padding, fan::vec2(gui::get_style().FramePadding.x,
      std::max(gui::get_style().FramePadding.y, gui::get_font_size() * 0.22f)));
    gui::push_style_var(gui::style_var_frame_rounding, 5.f);
    bool changed = false;

    render_language_row();
    // the Debug panel (numbers and graphs) beside the stream, like Chat or Channels: its X closes it too
    if (bool open = side_open[side_debug]; gui::settings_switch(fan::tr("Debug panel"), &open)) {
      if (open) {
        open_side_panel(side_debug);
      }
      else {
        close_side_panel(side_debug);
      }
    }
    gui::settings_row(fan::tr("Animations"), [&] {
      const char* names[] = {fan::tr("Off"), fan::tr("Slow"), fan::tr("Normal"), fan::tr("Fast")};
      if (int clicked = gui::segmented("##animations", names, 4, animations); clicked >= 0) {
        animations = clicked;
        apply_animation_speed();
        save_ui_config();
      }
    });
    settings_section_icon(icon_e::palette, fan::tr("THEMES"));
    settings_group_begin();
    f32_t swatch = std::round(gui::get_frame_height() * 1.15f);
    f32_t line_end = gui::get_cursor_screen_pos().x + gui::get_content_region_avail().x;
    const auto& presets = theme_presets();
    for (std::size_t i = 0; i < presets.size(); ++i) {
      if (i > 0 && gui::get_item_rect_max().x + gui::get_style().ItemSpacing.x + swatch <= line_end) {
        gui::same_line();
      }
      fan::vec2 at = gui::get_cursor_screen_pos();
      gui::push_id((int)i);
      bool clicked = gui::invisible_button("##theme_preset", fan::vec2(swatch, swatch));
      gui::pop_id();
      bool hovered = gui::is_item_hovered();
      auto* list = gui::get_window_draw_list();
      fan::vec2 center = at + fan::vec2(swatch, swatch) * 0.5f;
      const auto& accent = presets[i].value.accent;
      bool selected = std::fabs(accent.r - theme.accent.r) < 0.002f && std::fabs(accent.g - theme.accent.g) < 0.002f &&
        std::fabs(accent.b - theme.accent.b) < 0.002f && presets[i].value.style == theme.style;
      list->add_circle_filled(center, swatch * 0.38f, theme_pack(accent), 28);
      if (presets[i].value.style == 1) {
        // the Lantern look: its light grey pill over the blue
        list->add_rect_filled(center - fan::vec2(swatch * 0.24f, swatch * 0.09f), center + fan::vec2(swatch * 0.24f, swatch * 0.09f),
          0xffd8d8d8u, swatch * 0.09f);
      }
      if (selected) {
        list->add_circle(center, swatch * 0.5f - 1.f, 0xffffffffu, 28, 2.f);
      }
      else if (hovered) {
        list->add_circle(center, swatch * 0.5f - 1.f, 0x90ffffffu, 28, 1.5f);
      }
      if (hovered) {
        gui::set_tooltip(fan::tr(presets[i].name));
      }
      if (clicked) {
        theme = presets[i].value;
        changed = true;
        if (theme.style == 1) {
          // the whole Lantern look in one click: its misty backdrop fully blurred (unless a picture of one's own is
          // there) and its smaller text (Lantern's is about 16 px where ECPS' was about 19, measured in screenshots)
          if (background_image.empty() || background_image.rfind("builtin:", 0) == 0) {
            background_image = "builtin:glass";
            background_image_dim = 0.1f;
          }
          background_blur = -1.f; // the theme's own: full
          refresh_background_image();
          if (auto* settings = fan_settings_menu()) {
            settings->config.interface_.font_scale = 0.85f;
            gui::set_font_scale(0.85f);
            settings->mark_dirty();
          }
          save_theme();
        }
      }
    }

    settings_group_end();
    settings_section_icon(icon_e::download, fan::tr("SAVED"));
    settings_group_begin();
    gui::settings_row(fan::tr("Name"), [&] {
      // room for the button after it, also in a narrow panel
      f32_t button = gui::calc_text_size(fan::tr("Save##save_theme"), nullptr, true).x + gui::get_style().FramePadding.x * 2.f;
      gui::set_next_item_width(std::max(gui::get_content_region_avail().x - button - 6.f, 40.f));
      bool enter = gui::input_text("##save_theme_name", &theme_name_input, gui::input_text_flags_enter_returns_true);
      gui::same_line(0, 6.f);
      if (gui::button(fan::tr("Save##save_theme")) || (enter && !theme_name_input.empty())) {
        std::string name = theme_name_input.empty()
          ? fan::trf("Theme {}", saved_themes.size() + 1) : theme_name_input;
        saved_themes.push_back({name, theme});
        save_saved_themes();
        theme_name_input.clear();
      }
    });
    gui::settings_row(fan::tr("Theme file"), [&] {
      f32_t right = gui::get_cursor_screen_pos().x + gui::get_content_region_avail().x;
      if (gui::button(fan::tr("Import...##theme_import"))) {
        fan::graphics::open_file("json", [this](std::string_view path) {
          std::lock_guard<std::mutex> lock(picked_theme_mutex);
          picked_theme = std::string(path);
        });
      }
      f32_t button = gui::calc_text_size(fan::tr("Export...##theme_export"), nullptr, true).x + gui::get_style().FramePadding.x * 2.f;
      if (gui::get_item_rect_max().x + 6.f + button <= right) {
        gui::same_line(0, 6.f);
      }
      if (gui::button(fan::tr("Export...##theme_export"))) {
        export_theme({theme_name_input.empty() ? std::string("ECPS theme") : theme_name_input, theme});
      }
      if (gui::is_item_hovered()) {
        gui::set_tooltip(fan::tr("Saves the colours as they are now to a file. A background picture of your own is not in it"));
      }
    });
    take_picked_theme();
    render_theme_asked();
    for (std::size_t i = 0; i < saved_themes.size(); ++i) {
      gui::push_id((int)i);
      if (gui::button(saved_themes[i].name + "##saved_theme_use", fan::vec2(0, 0))) {
        theme = saved_themes[i].value;
        changed = true;
      }
      gui::same_line();
      if (gui::button(fan::tr("Export##saved_theme_export"))) {
        export_theme(saved_themes[i]);
      }
      gui::same_line();
      if (gui::button(fan::tr("x##saved_theme_delete"))) {
        saved_themes.erase(saved_themes.begin() + i);
        save_saved_themes();
        gui::pop_id();
        break;
      }
      gui::pop_id();
    }

    settings_group_end();
    settings_section_icon(icon_e::edit, fan::tr("CUSTOM"));
    settings_group_begin();
    gui::settings_row(fan::tr("Accent"), [&] {
      changed |= gui::color_edit3("##theme_accent", &theme.accent);
    });
    gui::settings_row(fan::tr("Background"), [&] {
      changed |= gui::color_edit3("##theme_background", &theme.background);
    });
    gui::settings_row(fan::tr("Image"), [&] {
      bool has_image = !background_image.empty();
      if (gui::button(has_image ? fan::tr("Change...##theme_background_image") : fan::tr("Choose...##theme_background_image"))) {
        fan::graphics::open_file("png,jpg,jpeg,webp,bmp,gif,mp4,mov,webm,mkv,m4v", [this](std::string_view path) {
          std::lock_guard<std::mutex> lock(picked_background_mutex);
          picked_background = std::string(path);
          background_was_picked = true;
        });
      }
      if (has_image) {
        // under it when both do not fit beside the label
        f32_t line_end = gui::get_cursor_screen_pos().x + gui::get_content_region_avail().x;
        f32_t remove_width = gui::calc_text_size(fan::tr("Remove##theme_background_image"), nullptr, true).x + gui::get_style().FramePadding.x * 2.f;
        if (gui::get_item_rect_max().x + 6.f + remove_width <= line_end) {
          gui::same_line(0, 6.f);
        }
        if (gui::button(fan::tr("Remove##theme_background_image"))) {
          // background_image_loaded keeps the old path: emptied too, the two matched and the picture stayed up
          background_image.clear();
          refresh_background_image();
          save_theme();
        }
      }
      if (gui::is_item_hovered()) {
        gui::set_tooltip(has_image ? background_image : fan::tr("A picture, GIF or video behind the panels"));
      }
    });
    // ready pictures, made by the program: a small preview of each, the chosen one ringed
    gui::settings_row(fan::tr("Ready-made"), [&] {
      static fan::graphics::image_t previews[std::size(builtin_backgrounds)];
      f32_t height = gui::get_frame_height() * 1.3f;
      fan::vec2 size(std::round(height * 16.f / 9.f), height);
      for (std::size_t i = 0; i < std::size(builtin_backgrounds); ++i) {
        if (!previews[i].valid()) {
          constexpr int w = 96, h = 54;
          std::vector<std::uint8_t> pixels = make_builtin_background(builtin_backgrounds[i].name, w, h, !backdrop_linear);
          fan::image::info_t info;
          info.data = pixels.data();
          info.size = fan::vec2i(w, h);
          info.channels = 4;
          previews[i] = owner->engine.image_load(info, builtin_background_properties());
        }
        if (i > 0 && gui::get_item_rect_max().x + gui::get_style().ItemSpacing.x + size.x <= line_end) {
          gui::same_line(0, 6.f);
        }
        std::string id = std::string("builtin:") + builtin_backgrounds[i].name;
        fan::vec2 at = gui::get_cursor_screen_pos();
        gui::image(previews[i], size);
        bool hovered = gui::is_item_hovered();
        bool chosen = background_image == id;
        auto* list = gui::get_window_draw_list();
        list->add_rect(at, at + size, chosen ? 0xffffffffu : hovered ? 0x90ffffffu : 0x30ffffffu, 4.f, 0, chosen ? 2.f : 1.f);
        if (hovered) {
          gui::set_mouse_cursor(gui::mouse_cursor_hand);
          gui::set_tooltip(fan::tr(builtin_backgrounds[i].label));
        }
        if (gui::is_item_clicked() && !chosen) {
          background_image = id;
          refresh_background_image();
          save_theme();
        }
      }
    });
    if (!background_image.empty()) {
      // how much of the picture shows: 100% is the file as it is, lower darkens it so the text reads better
      gui::settings_row(fan::tr("Picture strength"), [&] {
        f32_t strength = 1.f - background_image_dim;
        if (gui::slider("##theme_background_strength", &strength, 0.1f, 1.f, gui::slider_flags_always_clamp)) {
          background_image_dim = std::clamp(1.f - strength, 0.f, 0.9f);
        }
        if (gui::is_item_deactivated_after_edit()) {
          save_theme();
        }
      });
      // how soft the picture is: 0 sharp, 1 frosted glass. Made again when the mouse lets go (it takes a moment)
      gui::settings_row(fan::tr("Blur"), [&] {
        f32_t blur = background_blur_amount();
        if (gui::slider("##theme_background_blur", &blur, 0.f, 1.f, gui::slider_flags_always_clamp)) {
          background_blur = blur;
        }
        if (gui::is_item_deactivated_after_edit()) {
          refresh_background_image();
          save_theme();
        }
      });
      if (background_image_failed) {
        settings_warning(fan::tr("That picture could not be loaded"));
      }
    }
    if (gui::settings_switch(fan::tr("Background beside the stream"), &stream_bars_backdrop,
      fan::tr("The background fills the space beside the stream picture. Off: black bars"))) {
      save_theme();
    }
    if (gui::settings_switch(fan::tr("Text outline"), &text_outline, fan::tr("A dark outline around text, readable over a bright picture or video"))) {
      save_theme();
    }
    if (text_outline && gui::settings_switch(fan::tr("Shadow instead of outline"), &text_outline_shadow,
      fan::tr("A soft shadow below and right of the text instead of a ring around it"))) {
      save_theme();
    }
    gui::settings_row(fan::tr("Lightness"), [&] {
      changed |= gui::slider("##theme_backdrop", &theme.background_brightness, 0.02f, 0.4f, gui::slider_flags_always_clamp);
    });
    gui::settings_row(fan::tr("Panels"), [&] {
      changed |= gui::slider("##theme_panels", &theme.panel_opacity, 0.3f, 1.f, gui::slider_flags_always_clamp);
    });
    gui::settings_row(fan::tr("User list"), [&] {
      changed |= gui::slider("##theme_people", &theme.people_opacity, 0.f, 1.f, gui::slider_flags_always_clamp);
    });
    gui::settings_row(fan::tr("Glow"), [&] {
      changed |= gui::slider("##theme_glow", &theme.glow, 0.f, 1.5f, gui::slider_flags_always_clamp);
    });
    gui::settings_row(fan::tr("Contrast"), [&] {
      changed |= gui::slider("##theme_contrast", &theme.contrast, 0.f, 1.f, gui::slider_flags_always_clamp);
    });

    if (changed) {
      apply_theme();
      theme_dirty = true;
    }
    // written once the mouse lets go, not on every step of a drag
    if (theme_dirty && !gui::get_io().MouseDown[0]) {
      save_theme();
      theme_dirty = false;
    }
    settings_group_end();
    gui::pop_style_var(3);
  }

void render_thread_t::ecps_gui_t::show_background_frame(std::size_t index) {
    if (index >= background_frames.size()) {
      return;
    }
    auto& frame = background_frames[index];
    fan::image::info_t info;
    info.data = frame.data.get();
    info.size = fan::vec2i((int)frame.size.x, (int)frame.size.y);
    info.channels = frame.channels;
    if (background_image_texture.valid()) {
      background_image_texture.reload(info, background_image_properties());
    }
    else {
      background_image_texture = owner->engine.image_load(info, background_image_properties());
    }
  }

void render_thread_t::ecps_gui_t::load_gif_background(const std::string& path) {
    auto bytes = fan::io::file::read_binary(path);
    if (bytes.empty()) {
      background_image_failed = true;
      fan::print("background image: could not read", path);
      gui::notify(fan::tr("That background could not be opened"), gui::notice_e::problem);
      return;
    }
    if (bytes.size() > 64ull * 1024 * 1024) {
      background_image_failed = true;
      fan::print("background image: GIF file is too large:", path);
      return;
    }
    int* delays = nullptr;
    int width = 0, height = 0, frame_count = 0, channels = 0;
    unsigned char* data = ::stbi_load_gif_from_memory(bytes.data(), (int)bytes.size(), &delays,
      &width, &height, &frame_count, &channels, 4);
    if (!data || width <= 0 || height <= 0 || frame_count <= 0) {
      if (data) {
        ::stbi_image_free(data);
      }
      if (delays) {
        ::stbi_image_free(delays);
      }
      background_image_failed = true;
      fan::print("background image: could not decode the GIF:", path);
      gui::notify(fan::tr("That background could not be opened"), gui::notice_e::problem);
      return;
    }
    std::uint64_t frame_bytes = (std::uint64_t)width * height * 4;
    // a background is not worth hundreds of megabytes: keep the odd huge GIF from being copied frame by frame
    constexpr std::uint64_t max_frame_bytes = 64ull * 1024 * 1024;
    constexpr std::uint64_t max_total_bytes = 256ull * 1024 * 1024;
    if (width > 8192 || height > 8192 || frame_count > 1000 || frame_bytes > max_frame_bytes ||
      frame_bytes * (std::uint64_t)frame_count > max_total_bytes) {
      ::stbi_image_free(data);
      if (delays) {
        ::stbi_image_free(delays);
      }
      background_image_failed = true;
      fan::print("background image: GIF is too large:", path);
      return;
    }
    background_frames.clear();
    background_frame_delays_ms.clear();
    background_frames.reserve((std::size_t)frame_count);
    background_frame_delays_ms.reserve((std::size_t)frame_count);
    for (int i = 0; i < frame_count; ++i) {
      fan::image::owned_t frame;
      frame.size = fan::vec2ui((std::uint32_t)width, (std::uint32_t)height);
      frame.channels = 4;
      frame.data_size = (std::size_t)frame_bytes;
      frame.data = std::shared_ptr<std::uint8_t>(new std::uint8_t[frame.data_size], std::default_delete<std::uint8_t[]>());
      std::memcpy(frame.data.get(), data + (std::size_t)i * frame.data_size, frame.data_size);
      background_frames.push_back(std::move(frame));
      int delay = delays ? delays[i] : 100;
      background_frame_delays_ms.push_back(std::max(20, delay));
    }
    ::stbi_image_free(data);
    if (delays) {
      ::stbi_image_free(delays);
    }
    background_animated = true;
    background_frame_index = 0;
    background_frame_at = std::chrono::steady_clock::now() + std::chrono::milliseconds(background_frame_delays_ms.front());
    show_background_frame(0);
  }

void render_thread_t::ecps_gui_t::load_video_background(const std::string& path) {
    // opened and decoded on its worker (it takes up to half a second), the plain backdrop shows until the first picture.
    // draw_background_image takes the pictures, and tells when it failed
    background_video = std::make_unique<background_video_t>();
    background_video->start_worker(path, gui::get_io().DisplaySize);
  }

bool render_thread_t::ecps_gui_t::background_video_t::load(const std::string& path, fan::vec2 display) {
    if (!demuxer.open(path.c_str())) {
      fan::print("background video: could not open", path);
      return false;
    }
    {
      // another background was picked meanwhile, the render thread waits for this one to end
      std::lock_guard<std::mutex> lock(mutex);
      if (stop) {
        return false;
      }
    }
    if (!decoder.open()) {
      fan::print("background video: no decoder for", path);
      return false;
    }
    codec_name = demuxer.get_codec_name();
    fan::vec2ui source = demuxer.get_video_size();
    if (source.x == 0 || source.y == 0) {
      source = fan::vec2ui(1280, 720);
    }
    // As sharp as the window can show it (up to 4K): the video covers the window, a frame bigger than the window
    // would only be shrunk again. Never bigger than the file
    fan::vec2 limit(std::clamp(display.x, 1280.f, 3840.f), std::clamp(display.y, 720.f, 2160.f));
    // cover: the side that fills the window decides, the other one is cropped
    f32_t scale = std::min(std::max(limit.x / source.x, limit.y / source.y), 1.f);
    scale = std::min({ scale, 3840.f / source.x, 2160.f / source.y });
    target_size = fan::vec2ui(std::max(2u, (std::uint32_t)std::lround(source.x * scale) & ~1u),
      std::max(2u, (std::uint32_t)std::lround(source.y * scale) & ~1u));
    f32_t source_fps = demuxer.get_fps();
    if (!(source_fps > 1.f && source_fps < 1000.f)) {
      source_fps = 30.f;
    }
    frame_step = std::max(1, (int)std::ceil(source_fps / 60.5f));
    fps = source_fps / frame_step;
    return true;
  }

void render_thread_t::ecps_gui_t::background_video_t::wait_loaded() {
    std::unique_lock<std::mutex> lock(mutex);
    wake.wait_for(lock, std::chrono::seconds(2), [&] { return failed || shown || !ready.empty(); });
  }

bool render_thread_t::ecps_gui_t::background_video_t::decode_next(rgba_frame_t& out) {
    auto& video = *this;
    auto read_packet = [&] {
      return video.demuxer.needs_annexb()
        ? video.demuxer.read_annexb_packet(video.packet, video.packet_pts)
        : video.demuxer.read_raw_packet(video.packet, video.packet_pts);
    };
    // skipped frames over 60 fps: decoded (the next ones need them) but not shown
    for (int skip = 1; skip < video.frame_step; ++skip) {
      for (int attempts = 0; attempts < 256 && video.frames.empty(); ++attempts) {
        if (!read_packet()) {
          break;
        }
        auto decoded = video.decoder.decode_packet(video.packet.data(), video.packet.size(), video.codec_name,
          !video.yuv, video.yuv ? fan::vec2ui(0, 0) : video.target_size);
        video.frames.insert(video.frames.end(), std::make_move_iterator(decoded.begin()), std::make_move_iterator(decoded.end()));
      }
      if (!video.frames.empty()) {
        video.frames.erase(video.frames.begin());
      }
    }
    for (int attempts = 0; attempts < 256 && video.frames.empty(); ++attempts) {
      if (!read_packet()) {
        // loop: the background plays until another picture is chosen
        if (!video.demuxer.seek(0.f)) {
          return false;
        }
        video.decoder.flush();
        video.frames.clear();
        video.packet.clear();
        if (!read_packet()) {
          return false;
        }
      }
      auto decoded = video.decoder.decode_packet(video.packet.data(), video.packet.size(), video.codec_name,
        !video.yuv, video.yuv ? fan::vec2ui(0, 0) : video.target_size);
      if (!decoded.empty()) {
        video.frames.insert(video.frames.end(), std::make_move_iterator(decoded.begin()), std::make_move_iterator(decoded.end()));
      }
    }
    if (video.frames.empty()) {
      return false;
    }
    auto& frame = video.frames.front();
    out.pixels.clear();
    out.format = fan::graphics::image_format_e::undefined;
    if (frame.success && !frame.plane_data.empty() && video.yuv) {
      std::uint8_t format = fan::graphics::convert_pixel_format(frame.pixel_format);
      std::size_t planes_needed = format == fan::graphics::image_format_e::nv12 ? 2 : 3;
      bool usable = (format == fan::graphics::image_format_e::nv12 || format == fan::graphics::image_format_e::yuv420p ||
        format == fan::graphics::image_format_e::yuv444p) && frame.plane_data.size() >= planes_needed &&
        !frame.linesize.empty() && frame.linesize[0] > 0;
      if (!usable) {
        // a format the shader doesn't take (10 bit video): RGBA from the CPU from here on, as before
        fan::print("background video: frames in a format the graphics card path can't show, converted on the CPU");
        video.yuv = false;
        video.frames.clear();
        return decode_next(out);
      }
      out.format = format;
      out.size = frame.image_size;
      out.stride = (std::uint32_t)frame.linesize[0];
      for (std::size_t i = 0; i < planes_needed; ++i) {
        out.planes[i] = std::move(frame.plane_data[i]);
      }
    }
    else if (frame.success && !frame.plane_data.empty()) {
      out.pixels = std::move(frame.plane_data[0]);
      out.size = frame.image_size;
    }
    video.frames.erase(video.frames.begin());
    return true;
  }

void render_thread_t::ecps_gui_t::background_video_t::start_worker(const std::string& path, fan::vec2 display) {
    worker = std::thread([this, path, display] {
      std::int64_t began = startup_ms();
      bool loaded = load(path, display), first = true;
      std::int64_t opened = startup_ms();
      while (true) {
        {
          std::unique_lock<std::mutex> lock(mutex);
          // three frames ahead: enough to ride over a slow one, little memory even at 4K
          wake.wait(lock, [&] { return stop || ready.size() < 3; });
          if (stop) {
            return;
          }
        }
        rgba_frame_t frame;
        bool ok = loaded && decode_next(frame);
        if (loaded && std::exchange(first, false)) {
          std::string used = "decoder " + decoder.codec_name_ + (decoder.using_hardware_ ? " (graphics card)" : " (CPU)");
          std::int64_t now = startup_ms();
          if (ok) {
            fan::print("background video: " + std::to_string(target_size.x) + "x" + std::to_string(target_size.y) + " at " +
              std::to_string((int)std::lround(fps.load())) + " fps, " + used + ", first picture at " + std::to_string(now) +
              " ms (opening the file " + std::to_string(opened - began) + " ms, decoding " + std::to_string(now - opened) + " ms)");
          }
          else {
            // which decoder gave nothing, so a failing file can be told apart (the graphics card can't do 10-bit H.264)
            fan::print("background video: " + used + ", codec " + codec_name);
            fan::print("background video: could not decode a frame from", path);
          }
        }
        {
          std::lock_guard<std::mutex> lock(mutex);
          failed = !ok;
          if (ok && (!frame.pixels.empty() || !frame.planes[0].empty())) {
            ready.push_back(std::move(frame));
          }
        }
        wake.notify_all(); // wait_loaded
        if (!ok) {
          return;
        }
      }
    });
  }

void render_thread_t::ecps_gui_t::upload_background_frame(const background_video_t::rgba_frame_t& frame) {
    if (frame.format != fan::graphics::image_format_e::undefined && !frame.planes[0].empty() && frame.size.x && frame.size.y) {
      if (!background_view_made) {
        background_view.create_default(owner->engine.window.get_size());
        background_view_made = true;
      }
      if (!background_shape_made) {
        // under the stream's picture (depth 1), under the whole gui
        background_shape = fan::graphics::universal_image_renderer_t{{
          .render_view = &background_view,
          .position = fan::vec3(0, 0, 0),
          .size = fan::vec2(0, 0),
        }};
        background_shape_made = true;
      }
      std::array<void*, 4> planes {};
      for (std::size_t i = 0; i < frame.planes.size(); ++i) {
        planes[i] = frame.planes[i].empty() ? nullptr : (void*)frame.planes[i].data();
      }
      background_shape.reload(frame.format, planes.data(), fan::vec2(frame.stride, frame.size.y));
      background_shape_size = frame.size;
      background_shape_stride = frame.stride;
      background_shape_has_frame = true;
      return;
    }
    if (frame.pixels.empty() || frame.size.x == 0 || frame.size.y == 0) {
      return;
    }
    // RGBA after YUV (a 10 bit part): the picture is the texture again
    background_shape_has_frame = false;
    hide_background_shape();
    fan::image::info_t info;
    info.data = (void*)frame.pixels.data();
    info.size = fan::vec2i((int)frame.size.x, (int)frame.size.y);
    info.channels = 4;
    if (background_image_texture.valid()) {
      background_image_texture.reload(info, background_image_properties());
    }
    else {
      background_image_texture = owner->engine.image_load(info, background_image_properties());
    }
  }

void render_thread_t::ecps_gui_t::refresh_background_image() {
    f32_t blur = background_blur_amount();
    if (background_image_loaded == background_image && background_image_blur_loaded == blur) {
      return;
    }
    background_image_blur_loaded = blur;
    if (background_image_texture.valid()) {
      owner->engine.image_unload(background_image_texture);
      background_image_texture = {};
    }
    background_animated = false;
    background_frames.clear();
    background_frame_delays_ms.clear();
    background_frame_index = 0;
    background_frame_at = {};
    background_video.reset();
    background_shape_has_frame = false;
    hide_background_shape();
    background_image_loaded = background_image;
    background_image_failed = false;
    if (background_image.empty()) {
      return;
    }
    if (background_image.rfind("builtin:", 0) == 0) {
      // made at full hd, so a low blur stays sharp, then blurred like any picture
      constexpr int w = 1920, h = 1080;
      std::vector<std::uint8_t> pixels = make_builtin_background(std::string_view(background_image).substr(8), w, h, !backdrop_linear);
      if (pixels.empty()) {
        background_image_failed = true;
        return;
      }
      fan::image::info_t info;
      info.data = pixels.data();
      info.size = fan::vec2i(w, h);
      info.channels = 4;
      std::vector<std::uint8_t> blurred;
      int bw = 0, bh = 0;
      if (blur_picture(pixels.data(), w, h, 4, blur, blurred, bw, bh)) {
        info.data = blurred.data();
        info.size = fan::vec2i(bw, bh);
      }
      background_image_texture = owner->engine.image_load(info, builtin_background_properties());
      return;
    }
    std::string extension = std::filesystem::path(background_image).extension().string();
    std::transform(extension.begin(), extension.end(), extension.begin(),
      [](unsigned char c) { return (char)std::tolower(c); });
    if (extension == ".gif") {
      load_gif_background(background_image);
      return;
    }
    if (extension == ".mp4" || extension == ".mov" || extension == ".webm" || extension == ".mkv" || extension == ".m4v") {
      load_video_background(background_image);
      return;
    }
    auto loaded = ecps_load_image(background_image);
    if (!loaded) {
      background_image_failed = true;
      fan::print("background image:", loaded.error());
      return;
    }
    fan::image::info_t info;
    info.data = loaded->data.get();
    info.size = fan::vec2i((int)loaded->size.x, (int)loaded->size.y);
    info.channels = loaded->channels;
    std::vector<std::uint8_t> blurred;
    int bw = 0, bh = 0;
    if (blur_picture((const std::uint8_t*)info.data, info.size.x, info.size.y, info.channels, blur, blurred, bw, bh)) {
      info.data = blurred.data();
      info.size = fan::vec2i(bw, bh);
    }
    background_image_texture = owner->engine.image_load(info, background_image_properties());
  }

void render_thread_t::ecps_gui_t::draw_background_image() {
    // plays also while another window has the focus; only a minimized window (nothing to see) stops it, it goes on
    // when the window comes back
    bool animate = !owner->engine.window.is_minimized();
    if (background_video && !background_video->shown) {
      bool failed;
      {
        std::lock_guard<std::mutex> lock(background_video->mutex);
        failed = background_video->failed && background_video->ready.empty();
      }
      if (failed) {
        background_video.reset();
        background_image_failed = true;
        gui::notify(fan::tr("That background could not be opened"), gui::notice_e::problem);
      }
    }
    if (background_video && animate) {
      auto now = std::chrono::steady_clock::now();
      auto& video = *background_video;
      if (now >= video.next_frame) {
        auto interval = std::chrono::duration_cast<std::chrono::steady_clock::duration>(
          std::chrono::duration<double>(1.0 / video.fps.load()));
        std::optional<background_video_t::rgba_frame_t> frame;
        {
          // the window drawn less often than the video has frames: the ones already late are skipped, the video
          // keeps its speed instead of playing slower
          std::lock_guard<std::mutex> lock(video.mutex);
          if (!video.shown && !video.ready.empty()) {
            // its clock starts with the first picture, the time it took to load is not made up for
            video.shown = true;
            video.next_frame = now;
          }
          while (!video.ready.empty() && now >= video.next_frame) {
            frame = std::move(video.ready.front());
            video.ready.pop_front();
            video.next_frame += interval;
          }
        }
        if (frame) {
          video.wake.notify_one();
          upload_background_frame(*frame);
          // on the video's own clock; after a pause (minimized) or a slow stretch it starts from now
          if (now - video.next_frame > std::chrono::milliseconds(250)) {
            video.next_frame = now + interval;
          }
        }
      }
    }
    else if (background_animated && animate && !background_frames.empty()) {
      auto now = std::chrono::steady_clock::now();
      if (now >= background_frame_at) {
        background_frame_index = (background_frame_index + 1) % background_frames.size();
        background_frame_at = now + std::chrono::milliseconds(background_frame_delays_ms[background_frame_index]);
        show_background_frame(background_frame_index);
      }
    }
    if (background_shape_has_frame && background_shape_made) {
      fan::vec2 window = owner->engine.window.get_size();
      fan::vec2 image(background_shape_size);
      if (window.x <= 0.f || window.y <= 0.f || image.x <= 0.f || image.y <= 0.f) {
        return;
      }
      // its own viewport by number: render_view_t::set moves the engine's current one, this one kept the window
      // size it had when the video was loaded
      fan::graphics::camera_set_ortho(background_view.camera, fan::vec2(0, window.x), fan::vec2(0, window.y));
      fan::graphics::viewport_set(background_view.viewport, fan::vec2(0, 0), window);
      // cover the window: the sides that don't fit are cropped. The planes are as wide as their rows in memory
      // (stride), the picture is the left part of that
      f32_t scale = std::max(window.x / image.x, window.y / image.y);
      fan::vec2 shown = image * scale;
      fan::vec2 crop = (shown - window) / shown * 0.5f;
      fan::vec2 used(image.x / std::max<f32_t>((f32_t)background_shape_stride, image.x), 1.f);
      background_shape.set_position(fan::vec3(window.x * 0.5f, window.y * 0.5f, 0.f));
      background_shape.set_size(window * 0.5f);
      background_shape.set_tc_position(fan::vec2(crop.x * used.x, crop.y));
      background_shape.set_tc_size(fan::vec2((1.f - 2.f * crop.x) * used.x, 1.f - 2.f * crop.y));
      background_shape_frame = theme_frame;
      fan::vec2 origin = gui::get_window_pos();
      fan::vec2 display = gui::get_io().DisplaySize;
      f32_t dim = std::clamp(background_image_dim, 0.f, 0.9f);
      if (dim > 0.f) {
        gui::get_window_draw_list()->add_rect_filled(origin, origin + display, (std::uint32_t)std::lround(dim * 255.f) << 24);
      }
      return;
    }
    if (!background_image_texture.valid()) {
      return;
    }
    fan::vec2 display = gui::get_io().DisplaySize;
    fan::vec2 image_size = background_image_texture.get_size();
    if (display.x <= 0.f || display.y <= 0.f || image_size.x <= 0.f || image_size.y <= 0.f) {
      return;
    }
    // cover the window: the picture keeps its aspect and the sides that don't fit are cropped
    f32_t scale = std::max(display.x / image_size.x, display.y / image_size.y);
    fan::vec2 shown = image_size * scale;
    fan::vec2 crop = (shown - display) / shown * 0.5f;
    fan::vec2 origin = gui::get_window_pos();
    gui::set_cursor_screen_pos(origin);
    gui::image(background_image_texture, display, fan::vec2(crop.x, crop.y), fan::vec2(1.f - crop.x, 1.f - crop.y));
    f32_t dim = std::clamp(background_image_dim, 0.f, 0.9f);
    if (dim > 0.f) {
      auto* list = gui::get_window_draw_list();
      list->add_rect_filled(origin, origin + display, (std::uint32_t)std::lround(dim * 255.f) << 24);
    }
  }

void render_thread_t::ecps_gui_t::setup_backdrop() {
    // ECPS's themes are made on top of this spacing, not of fan's newer default look
    gui::settings_menu_t::set_settings_theme();
    // the window's background colour shows as a dark gray. Whether the clear colour is taken as linear or as it
    // looks depends on the renderer, the old value tells which
    fan::color current = gui::get_color(gui::col_window_bg);
    backdrop_linear = current.r < 0.05f;
    apply_backdrop_color();

    // one soft round spot, white, its alpha falling off smoothly to the edge; tinted when drawn
    const int n = 128;
    glow_pixels.assign((std::size_t)n * n * 4, 255);
    for (int y = 0; y < n; ++y) {
      for (int x = 0; x < n; ++x) {
        f32_t dx = (x + 0.5f) / n * 2.f - 1.f;
        f32_t dy = (y + 0.5f) / n * 2.f - 1.f;
        f32_t a = std::clamp(1.f - std::sqrt(dx * dx + dy * dy), 0.f, 1.f);
        a = a * a * (3.f - 2.f * a);
        glow_pixels[((std::size_t)y * n + x) * 4 + 3] = (std::uint8_t)std::lround(a * 255.f);
      }
    }
    glow_image = owner->engine.image_load(fan::image::info_t{glow_pixels.data(), fan::vec2i(n, n), 4}, {
      .min_filter = fan::graphics::image_filter_e::linear,
      .mag_filter = fan::graphics::image_filter_e::linear,
    });
  }

void render_thread_t::ecps_gui_t::render_backdrop() {
    {
      std::string picked;
      bool was_picked = false;
      {
        std::lock_guard<std::mutex> lock(picked_background_mutex);
        was_picked = std::exchange(background_was_picked, false);
        picked = std::move(picked_background);
        picked_background.clear();
      }
      if (was_picked) {
        background_image = std::move(picked);
        background_image_loaded.clear();
        refresh_background_image();
        save_theme();
      }
    }
    refresh_background_image();
    if (!glow_image.valid() && !has_background_picture() && !background_video) {
      return;
    }
    fan::vec2 display = gui::get_io().DisplaySize;
    fan::vec2 origin = gui::get_window_pos();
    f32_t t = std::chrono::duration<f32_t>(std::chrono::steady_clock::now() - backdrop_started).count();
    struct glow_t {
      f32_t x, y, radius, speed, phase;
      fan::color color;
    };
    // the lights are the accent's colour and two neighbours of it on the colour wheel, in the gui's colour space
    f32_t hue = theme_hue();
    auto light = [&](f32_t shift, f32_t alpha) {
      // Lantern: cool grey lights, like a dim blurred picture behind the glass
      fan::color shown = lantern_style ? fan::color(0.62f + shift, 0.66f + shift, 0.76f, 1.f)
        : theme_hsv_to_rgb(hue + shift, 0.95f * theme_saturation(), 1.f);
      return fan::color(std::pow(shown.r, 2.2f), std::pow(shown.g, 2.2f), std::pow(shown.b, 2.2f), alpha * theme.glow);
    };
    const glow_t glows[] = {
      {0.16f, 0.20f, 0.55f, 0.050f, 0.0f, light(0.f, 0.26f)},
      {0.84f, 0.28f, 0.50f, 0.040f, 2.1f, light(0.11f, 0.20f)},
      {0.62f, 0.86f, 0.60f, 0.035f, 4.2f, light(-0.04f, 0.18f)},
      {0.12f, 0.92f, 0.45f, 0.045f, 1.3f, light(0.015f, 0.16f)},
    };
    auto draw_glows = [&] {
      for (const auto& glow : glows) {
        f32_t a = t * glow.speed * 6.2831853f + glow.phase;
        fan::vec2 center(display.x * (glow.x + 0.09f * std::sin(a)), display.y * (glow.y + 0.09f * std::cos(a * 0.8f)));
        f32_t radius = std::max(display.x, display.y) * glow.radius * (1.f + 0.1f * std::sin(a * 1.3f));
        gui::set_cursor_screen_pos(origin + center - fan::vec2(radius, radius));
        gui::image(glow_image, fan::vec2(radius * 2.f, radius * 2.f), fan::vec2(0, 0), fan::vec2(1, 1), glow.color);
      }
    };
    auto draw_all = [&] {
      draw_background_image();
      // the lights are for the plain backdrop: over a picture they lightened it, it looked whitish next to the file
      if (glow_image.valid() && !has_background_picture()) {
        draw_glows();
      }
    };
    // The background and the lights everywhere except the stream area (last frame's): drawn over it, they covered
    // the picture, which the engine draws under the whole gui. The stream area draws its own black bars beside it
    if (stream_area_shown) {
      // the window cut around the places left out: each piece split into up to four around every hole
      struct piece_t { fan::vec2 a, b; };
      std::vector<piece_t> pieces{{origin, origin + display}};
      // edges on whole pixels: the GPU's clip rounds a fractional edge down on both sides of it, which left a row
      // between two pieces undrawn, a black line across the window
      for (auto& p : pieces) {
        p.a = fan::vec2(std::round(p.a.x), std::round(p.a.y));
        p.b = fan::vec2(std::round(p.b.x), std::round(p.b.y));
      }
      auto cut = [&](fan::vec2 h0, fan::vec2 h1) {
        h0 = fan::vec2(std::round(h0.x), std::round(h0.y));
        h1 = fan::vec2(std::round(h1.x), std::round(h1.y));
        std::vector<piece_t> next;
        for (const auto& p : pieces) {
          fan::vec2 c0(std::max(p.a.x, h0.x), std::max(p.a.y, h0.y));
          fan::vec2 c1(std::min(p.b.x, h1.x), std::min(p.b.y, h1.y));
          if (c1.x <= c0.x || c1.y <= c0.y) {
            next.push_back(p);
            continue;
          }
          next.push_back({p.a, fan::vec2(p.b.x, c0.y)});
          next.push_back({fan::vec2(p.a.x, c1.y), p.b});
          next.push_back({fan::vec2(p.a.x, c0.y), fan::vec2(c0.x, c1.y)});
          next.push_back({fan::vec2(c1.x, c0.y), fan::vec2(p.b.x, c1.y)});
        }
        pieces.swap(next);
      };
      cut(stream_area_min, stream_area_max);
      if (stream_hole2_shown) {
        cut(stream_hole2_min, stream_hole2_max);
      }
      for (const auto& part : pieces) {
        if (part.b.x > part.a.x && part.b.y > part.a.y) {
          gui::push_clip_rect(part.a, part.b, true);
          draw_all();
          gui::pop_clip_rect();
        }
      }
    }
    else {
      draw_all();
    }
    gui::set_cursor_screen_pos(origin);
  }

void render_thread_t::ecps_gui_t::push_theme() {
    theme_colors_pushed = 0;
    theme_vars_pushed = 0;
    // the video background is placed while the backdrop is drawn: a frame without it (a full screen stream) hides it
    if (background_shape_made && background_shape_frame + 1 < theme_frame) {
      hide_background_shape();
    }
    ++theme_frame;
    gui::set_text_outline(text_outline ? 1.f : 0.f, fan::color(0.f, 0.f, 0.f, 0.85f));
    gui::set_text_outline_shadow(text_outline_shadow);
    auto color = [this](gui::col_t index, fan::color value) {
      gui::push_style_color(index, value);
      ++theme_colors_pushed;
    };
    auto var = [this](auto index, auto value) {
      gui::push_style_var(index, value);
      ++theme_vars_pushed;
    };
    // every colour below is made from the accent and the backdrop's colour. With the default theme they come out as
    // the blues this panel always had
    const fan::color& A = theme.accent;
    fan::color shown_bg = theme_background_display();
    fan::color bg(std::pow(shown_bg.r, 2.2f), std::pow(shown_bg.g, 2.2f), std::pow(shown_bg.b, 2.2f), 1.f);
    f32_t opacity = theme.panel_opacity;
    auto toward_white = [&](f32_t amount, f32_t alpha) {
      return fan::color(A.r + (1.f - A.r) * amount, A.g + (1.f - A.g) * amount, A.b + (1.f - A.b) * amount, alpha);
    };
    fan::color field(bg.r * 3.f + A.r * 0.01f, bg.g * 3.f + A.g * 0.01f, bg.b * 3.f + A.b * 0.01f, opacity);
    fan::color field_hover(field.r * 2.5f, field.g * 2.5f, field.b * 2.5f, std::min(opacity + 0.08f, 1.f));
    fan::color field_dim(field.r, field.g, field.b, std::max(opacity - 0.12f, 0.2f));
    // the accent made darker as a whole (each channel alike, so every hue keeps its colour)
    fan::color blue_dim(A.r * 0.2f, A.g * 0.2f, A.b * 0.2f, 1.f);
    fan::color blue(A.r * 0.38f, A.g * 0.38f, A.b * 0.38f, 1.f);
    fan::color blue_bright = A;
    f32_t k = theme.contrast;
    fan::color line(bg.r * 3.f + 0.02f, bg.g * 3.f + 0.02f, bg.b * 3.f + 0.02f, 1.f);

    color(gui::col_frame_bg, field);
    color(gui::col_frame_bg_hovered, field_hover);
    color(gui::col_frame_bg_active, blue_dim);
    color(gui::col_button, fan::color(A.r * 0.1f, A.g * 0.1f, A.b * 0.1f, std::min(opacity + 0.03f, 1.f)));
    color(gui::col_button_hovered, blue_dim);
    color(gui::col_button_active, blue);
    color(gui::col_header, blue_dim);
    color(gui::col_header_hovered, blue);
    color(gui::col_header_active, fan::color(A.r * 0.5f, A.g * 0.5f, A.b * 0.5f, 1.f));
    color(gui::col_check_mark, blue_bright);
    color(gui::col_slider_grab, blue_bright);
    color(gui::col_slider_grab_active, toward_white(0.15f, 1.f));
    color(gui::col_tab, field_dim);
    color(gui::col_tab_hovered, blue_dim);
    color(gui::col_tab_selected, blue);
    color(gui::col_tab_selected_overline, blue_bright);
    color(gui::col_tab_dimmed, field_dim);
    color(gui::col_tab_dimmed_selected, blue_dim);
    color(gui::col_border, toward_white(0.28f, 0.22f + 0.78f * k));
    // the panels: a faint veil of the Background colour over the backdrop while they are see-through, turning into the background's own
    // colour (a little lighter) as Panels goes to 1. Made from the accent alone it showed grey over a black theme
    {
      f32_t solid = std::clamp((opacity - 0.72f) / 0.28f, 0.f, 1.f);
      // the veil is the Background colour lighter, as light as the backdrop allows (dark backdrop, dark veil). It was
      // made from the accent, so the accent coloured the panels and the background only the hidden backdrop
      fan::color veil_shown = theme_hsv_to_rgb(theme_hue(), theme_saturation() * 0.7f, std::min(0.45f, theme.background_brightness * 3.2f));
      fan::color veil(std::pow(veil_shown.r, 2.2f), std::pow(veil_shown.g, 2.2f), std::pow(veil_shown.b, 2.2f), 1.f);
      fan::color own(std::min(bg.r * 2.5f + A.r * 0.015f, 1.f), std::min(bg.g * 2.5f + A.g * 0.015f, 1.f), std::min(bg.b * 2.5f + A.b * 0.015f, 1.f), 1.f);
      color(gui::col_child_bg, fan::color(veil.r + (own.r - veil.r) * solid, veil.g + (own.g - veil.g) * solid,
        veil.b + (own.b - veil.b) * solid, 0.045f + 0.955f * solid));
    }
    color(gui::col_separator, line);
    color(gui::col_separator_hovered, blue);
    color(gui::col_separator_active, blue_bright);
    color(gui::col_popup_bg, fan::color(bg.r * 2.f, bg.g * 2.f, bg.b * 2.f, 0.94f));
    color(gui::col_table_header_bg, fan::color(blue_dim.r * 0.3f, blue_dim.g * 0.3f, blue_dim.b * 0.3f, 0.7f));
    color(gui::col_table_border_strong, line);
    color(gui::col_table_border_light, fan::color(line.r * 0.6f, line.g * 0.6f, line.b * 0.6f, 1.f));
    color(gui::col_table_row_bg_alt, fan::color(1.f, 1.f, 1.f, 0.025f));
    color(gui::col_scrollbar_bg, fan::color(0.f, 0.f, 0.f, 0.f));
    color(gui::col_scrollbar_grab, fan::color(blue_dim.r * 0.9f, blue_dim.g * 0.9f, blue_dim.b * 0.9f, 0.8f));
    color(gui::col_scrollbar_grab_hovered, blue_dim);
    color(gui::col_scrollbar_grab_active, blue);
    color(gui::col_menu_bar_bg, fan::color(bg.r * 1.6f, bg.g * 1.6f, bg.b * 1.6f, 1.f));
    color(gui::col_title_bg, fan::color(bg.r * 1.6f, bg.g * 1.6f, bg.b * 1.6f, 1.f));
    color(gui::col_title_bg_active, fan::color(bg.r * 2.2f, bg.g * 2.2f, bg.b * 2.2f, 1.f));
    color(gui::col_text_selected_bg, fan::color(A.r, A.g, A.b, 0.35f));
    color(gui::col_resize_grip, fan::color(0.f, 0.f, 0.f, 0.f));
    // the rest of ImGui's own colours that default to blue: links, keyboard focus, drop targets, graphs
    color(gui::col_text_link, toward_white(0.4f, 1.f));
    color(gui::col_nav_cursor, blue_bright);
    color(gui::col_drag_drop_target, blue_bright);
    color(gui::col_docking_preview, fan::color(A.r, A.g, A.b, 0.5f));
    color(gui::col_resize_grip_hovered, blue);
    color(gui::col_resize_grip_active, blue_bright);
    color(gui::col_plot_lines, toward_white(0.3f, 1.f));
    color(gui::col_plot_histogram, blue_bright);
    color(gui::col_tab_dimmed_selected_overline, blue_dim);
    // high contrast: white text, the grey of disabled text much lighter
    if (k > 0.f) {
      color(gui::col_text, fan::color(1.f, 1.f, 1.f, 1.f));
      color(gui::col_text_disabled, fan::color(0.45f + 0.3f * k, 0.45f + 0.3f * k, 0.45f + 0.3f * k, 1.f));
    }

    var(gui::style_var_frame_rounding, 6.f);
    var(gui::style_var_child_rounding, 10.f);
    var(gui::style_var_popup_rounding, 8.f);
    // a rounder, wider handle on the sliders: the thin tall bar looked rough
    var(gui::style_var_grab_rounding, 9.f);
    var(gui::style_var_grab_min_size, 18.f);
    var(gui::style_var_tab_rounding, 5.f);
    var(gui::style_var_scrollbar_rounding, 6.f);

    apply_theme_fonts();
    if (theme.style == 1) {
      // Lantern: charcoal glass. Panels a see-through dark grey with a thin light edge, fields and buttons a lighter
      // grey with the same edge, a light grey pill for what is chosen, white ticks and handles, rounder everything
      // shared with the web gui (theme_shared.h)
      fan::color panel = ecps_theme::apply_lantern(opacity, k, color, var);
      // drawn once per outer panel by glass_sheen, inner panels stay clear
      auto byte = [](f32_t v) { return (std::uint32_t)std::clamp((int)std::lround(v * 255.f), 0, 255); };
      lantern_panel_u32 = byte(panel.r) | (byte(panel.g) << 8) | (byte(panel.b) << 16) | (byte(panel.a) << 24);
    }
  }

void render_thread_t::ecps_gui_t::pop_theme() {
    gui::pop_style_color(theme_colors_pushed);
    gui::pop_style_var(theme_vars_pushed);
  }

void render_thread_t::ecps_gui_t::draw_resizable_preview(fan::graphics::image_t image, fan::vec2 image_size, bool with_drawings) {
    if (image_size.x <= 0 || image_size.y <= 0) {
      return;
    }
    f32_t avail = std::max(gui::get_content_region_avail().x, 1.f);
    f32_t width = std::max(80.f, avail * preview_fraction);
    fan::vec2 size(width, width * image_size.y / image_size.x);
    fan::vec2 at = gui::get_cursor_screen_pos();
    gui::image(image, size);
    if (with_drawings) {
      draw_strokes(gui::get_window_draw_list(), at, size, (std::uint32_t)ecps_backend.session_id.i);
    }

    f32_t grip = 16.f;
    gui::set_cursor_screen_pos(at + size - fan::vec2(grip, grip));
    gui::invisible_button("##preview_resize", fan::vec2(grip, grip));
    bool hovered = gui::is_item_hovered();
    bool active = gui::is_item_active();
    if (hovered || active) {
      gui::set_mouse_cursor(gui::mouse_cursor_resize_nwse);
    }
    if (hovered && !active) {
      gui::set_tooltip(fan::tr("Drag to resize"));
    }
    if (active) {
      preview_fraction = std::clamp(preview_fraction + gui::get_io().MouseDelta.x / avail, 0.25f, 1.f);
    }
    else if (preview_resizing) {
      save_ui_config();
    }
    preview_resizing = active;

    // three short diagonal lines in the corner, on a dark patch so they show on any picture
    auto* list = gui::get_window_draw_list();
    fan::vec2 corner = at + size;
    list->add_triangle_filled(corner - fan::vec2(grip, 0), corner, corner - fan::vec2(0, grip), 0xa0000000u);
    std::uint32_t ink = hovered || active ? accent_hover_u32 : 0xffd0d0d0u;
    for (f32_t d : {4.f, 8.f, 12.f}) {
      list->add_line(corner - fan::vec2(d, 2.f), corner - fan::vec2(2.f, d), ink, 1.5f);
    }
    gui::set_cursor_screen_pos(fan::vec2(at.x, at.y + size.y + gui::get_style().ItemSpacing.y));
    gui::dummy(fan::vec2(0, 0));
  }

// ---- gui/theme.h

auto render_thread_t::ecps_gui_t::background_image_properties() const -> fan::graphics::image_load_properties_t {
    auto properties = smooth_image();
    if (backdrop_linear) {
      properties.format = fan::graphics::image_format_e::r8g8b8a8_srgb;
    }
    return properties;
  }

auto render_thread_t::ecps_gui_t::builtin_background_properties() const -> fan::graphics::image_load_properties_t {
    auto properties = smooth_image();
    properties.format = fan::graphics::image_format_e::r8g8b8a8_srgb;
    return properties;
  }

void render_thread_t::ecps_gui_t::hide_background_shape() {
    if (background_shape_made) {
      background_shape.set_size(fan::vec2(0, 0));
    }
  }

fan::json render_thread_t::ecps_gui_t::saved_theme_t::to_json() const {
      fan::json j = fan::json::object();
      j["name"] = name;
      fan::json accent = fan::json::array();
      accent.push_back((double)value.accent.r);
      accent.push_back((double)value.accent.g);
      accent.push_back((double)value.accent.b);
      j["accent"] = accent;
      fan::json background = fan::json::array();
      background.push_back((double)value.background.r);
      background.push_back((double)value.background.g);
      background.push_back((double)value.background.b);
      j["background"] = background;
      j["background_brightness"] = value.background_brightness;
      j["panel_opacity"] = value.panel_opacity;
      j["glow"] = value.glow;
      j["contrast"] = value.contrast;
      j["people_opacity"] = value.people_opacity;
      j["style"] = value.style;
      return j;
    }

auto render_thread_t::ecps_gui_t::saved_theme_t::from_json(const fan::json& j) -> saved_theme_t {
      saved_theme_t out;
      out.name = j.value("name", std::string("Theme"));
      auto read_color = [](const fan::json& a, fan::color& c) {
        if (a.is_array() && a.size() == 3) {
          c = fan::color(std::clamp((f32_t)a[0].get<double>(), 0.f, 1.f),
            std::clamp((f32_t)a[1].get<double>(), 0.f, 1.f), std::clamp((f32_t)a[2].get<double>(), 0.f, 1.f), 1.f);
        }
      };
      if (j.contains("accent")) read_color(j["accent"], out.value.accent);
      if (j.contains("background")) read_color(j["background"], out.value.background);
      out.value.background_brightness = std::clamp((f32_t)j.value("background_brightness", 0.14), 0.02f, 0.4f);
      out.value.panel_opacity = std::clamp((f32_t)j.value("panel_opacity", 0.72), 0.3f, 1.f);
      out.value.glow = std::clamp((f32_t)j.value("glow", 1.0), 0.f, 1.5f);
      out.value.contrast = std::clamp((f32_t)j.value("contrast", 0.0), 0.f, 1.f);
      out.value.people_opacity = std::clamp((f32_t)j.value("people_opacity", 0.0), 0.f, 1.f);
      out.value.style = std::clamp(j.value("style", 0), 0, 1);
      return out;
    }

auto render_thread_t::ecps_gui_t::theme_presets() -> const std::vector<theme_preset_t>& {
    // colours as they look on screen, taken into the gui's space
    auto lin = [](f32_t r, f32_t g, f32_t b) { return fan::color(std::pow(r, 2.2f), std::pow(g, 2.2f), std::pow(b, 2.2f), 1.f); };
    // a preset's backdrop has the accent's hue, as many of the colours did before they were picked separately
    auto make = [](fan::color accent, f32_t brightness, f32_t tint, f32_t opacity, f32_t glow, f32_t contrast = 0.f) {
      f32_t h, s, v;
      theme_rgb_to_hsv(std::pow(accent.r, 1.f / 2.2f), std::pow(accent.g, 1.f / 2.2f), std::pow(accent.b, 1.f / 2.2f), h, s, v);
      fan::color shown = theme_hsv_to_rgb(h, tint, 1.f);
      theme_t t;
      t.accent = accent;
      t.background = fan::color(std::pow(shown.r, 2.2f), std::pow(shown.g, 2.2f), std::pow(shown.b, 2.2f), 1.f);
      t.background_brightness = brightness;
      t.panel_opacity = opacity;
      t.glow = glow;
      t.contrast = contrast;
      return t;
    };
    static const std::vector<theme_preset_t> list = {
      {"Blue", make(fan::color(0.1f, 0.35f, 1.f, 1.f), 0.14f, 0.64f, 0.72f, 1.f)},
      {"Violet", make(lin(0.62f, 0.45f, 1.f), 0.15f, 0.60f, 0.72f, 1.f)},
      {"Emerald", make(lin(0.30f, 0.85f, 0.55f), 0.11f, 0.55f, 0.72f, 1.f)},
      {"Crimson", make(lin(1.f, 0.38f, 0.42f), 0.14f, 0.60f, 0.72f, 1.f)},
      {"Amber", make(lin(1.f, 0.72f, 0.28f), 0.13f, 0.55f, 0.72f, 1.f)},
      {"Graphite", make(lin(0.75f, 0.78f, 0.85f), 0.09f, 0.12f, 0.80f, 0.5f)},
      // near black, no colour and no lights, solid panels
      {"Dark", make(lin(0.62f, 0.66f, 0.74f), 0.03f, 0.f, 1.f, 0.f)},
      // black, yellow and white: everything solid and outlined, for reading it easily
      {"High contrast", make(lin(1.f, 0.86f, 0.f), 0.02f, 0.f, 1.f, 0.f, 1.f)},
      // charcoal glass like the Lantern launcher: grey panels with thin light edges, a light grey pill for what is
      // chosen, blue switches, Segoe UI
      {"Lantern", [&] {
        // a cool blue-grey backdrop, lighter than the panels, so they stand out as dark glass over it. Panels mostly
        // solid as Lantern's: the glass feel comes from the soft backdrop in the gaps around them
        theme_t t = make(lin(0.04f, 0.47f, 0.9f), 0.1f, 0.22f, 0.88f, 0.45f);
        t.style = 1;
        return t;
      }()},
    };
    return list;
  }

void render_thread_t::ecps_gui_t::theme_rgb_to_hsv(f32_t r, f32_t g, f32_t b, f32_t& h, f32_t& s, f32_t& v) {
    f32_t hi = std::max({r, g, b});
    f32_t lo = std::min({r, g, b});
    f32_t d = hi - lo;
    v = hi;
    s = hi <= 0.f ? 0.f : d / hi;
    if (d <= 0.f) {
      h = 0.f;
    }
    else if (hi == r) {
      h = std::fmod((g - b) / d, 6.f);
    }
    else if (hi == g) {
      h = (b - r) / d + 2.f;
    }
    else {
      h = (r - g) / d + 4.f;
    }
    h /= 6.f;
    if (h < 0.f) {
      h += 1.f;
    }
  }

fan::color render_thread_t::ecps_gui_t::theme_hsv_to_rgb(f32_t h, f32_t s, f32_t v, f32_t a) {
    h = h - std::floor(h);
    f32_t c = v * s;
    f32_t x = c * (1.f - std::fabs(std::fmod(h * 6.f, 2.f) - 1.f));
    f32_t m = v - c;
    f32_t r = 0, g = 0, b = 0;
    int sector = (int)(h * 6.f) % 6;
    switch (sector) {
      case 0: r = c; g = x; break;
      case 1: r = x; g = c; break;
      case 2: g = c; b = x; break;
      case 3: g = x; b = c; break;
      case 4: r = x; b = c; break;
      default: r = c; b = x; break;
    }
    return fan::color(r + m, g + m, b + m, a);
  }

f32_t render_thread_t::ecps_gui_t::theme_hue() const {
    f32_t h, s, v;
    theme_rgb_to_hsv(std::pow(theme.background.r, 1.f / 2.2f), std::pow(theme.background.g, 1.f / 2.2f), std::pow(theme.background.b, 1.f / 2.2f), h, s, v);
    return h;
  }

f32_t render_thread_t::ecps_gui_t::theme_saturation() const {
    f32_t h, s, v;
    theme_rgb_to_hsv(std::pow(theme.background.r, 1.f / 2.2f), std::pow(theme.background.g, 1.f / 2.2f), std::pow(theme.background.b, 1.f / 2.2f), h, s, v);
    return s;
  }

std::uint32_t render_thread_t::ecps_gui_t::theme_pack(const fan::color& c) {
    auto byte = [](f32_t v) { return (std::uint32_t)std::lround(std::clamp(v, 0.f, 1.f) * 255.f); };
    return 0xff000000u | (byte(c.b) << 16) | (byte(c.g) << 8) | byte(c.r);
  }

bool render_thread_t::ecps_gui_t::begin_docked_panel(const char* id, fan::vec2 size, int side) {
    gui::push_style_var(gui::style_var_child_rounding, 0.f);
    gui::push_style_var(gui::style_var_child_border_size, 0.f);
    bool open = gui::begin_child(id, size, gui::child_flags_always_use_window_padding);
    gui::pop_style_var(2);
    docked_glass(gui::get_window_draw_list(), gui::get_window_pos(), gui::get_window_pos() + gui::get_window_size(), side, lantern_style);
    return open;
  }

void render_thread_t::ecps_gui_t::docked_glass(gui::draw_list_t* list, fan::vec2 min, fan::vec2 max, int side, bool fill) {
    list->push_clip_rect(min, max, false);
    if (fill) {
      list->add_rect_filled(min, max, lantern_style ? lantern_panel_u32 : gui::get_color_u32(gui::col_child_bg));
    }
    fan::vec2 a = side == 0 ? min : side == 1 ? min : fan::vec2(max.x - 1.f, min.y);
    fan::vec2 b = side == 0 ? fan::vec2(min.x + 1.f, max.y) : side == 1 ? fan::vec2(max.x, min.y + 1.f) : max;
    list->add_rect_filled(a, b, gui::tone::border);
    list->pop_clip_rect();
  }

void render_thread_t::ecps_gui_t::glass_sheen() {
    if (!lantern_style) {
      return;
    }
    auto* list = gui::get_window_draw_list();
    fan::vec2 pos = gui::get_window_pos();
    fan::vec2 size = gui::get_window_size();
    if (size.x < 8.f || size.y < 8.f) {
      return;
    }
    f32_t round = std::min(gui::get_style().ChildRounding, std::min(size.x, size.y) * 0.5f);
    list->push_clip_rect(pos, pos + size, false);
    // the glass itself, then the edge again (ImGui drew it before this, under the glass)
    list->add_rect_filled(pos, pos + size, lantern_panel_u32, round);
    list->add_rect(pos, pos + size, gui::get_color_u32(gui::col_border), round, 0, 1.f);
    f32_t fade = std::max(size.y * 0.35f, round + 4.f);
    // No light fading down the panel: a gradient that faint over a dark panel shows as bands, the window has 8 bits
    // per colour and nothing breaks the steps up (measured in screenshots: steps of 2-3 shades every 10-30 pixels).
    // Only a thin second line under the edge, so the edge reads as a bevel of glass
    (void)fade;
    list->path_arc_to(pos + fan::vec2(round, round + 1.f), round - 0.5f, 3.14159265f, 3.14159265f * 1.5f);
    list->path_arc_to(pos + fan::vec2(size.x - round, round + 1.f), round - 0.5f, 3.14159265f * 1.5f, 3.14159265f * 2.f);
    list->path_stroke(0x0cffffffu, 0, 1.f);
    // the lit top edge, along the rounded corners
    list->path_arc_to(pos + fan::vec2(round, round), round - 0.5f, 3.14159265f, 3.14159265f * 1.5f);
    list->path_arc_to(pos + fan::vec2(size.x - round, round), round - 0.5f, 3.14159265f * 1.5f, 3.14159265f * 2.f);
    list->path_stroke(0x2effffffu, 0, 1.f);
    list->pop_clip_rect();
  }

std::uint32_t render_thread_t::ecps_gui_t::accent_scaled(f32_t scale, std::uint32_t alpha) {
    auto part = [&](int shift) { return (std::uint32_t)std::clamp((int)std::lround(((accent_u32 >> shift) & 0xff) * scale), 0, 255); };
    return (alpha << 24) | (part(16) << 16) | (part(8) << 8) | part(0);
  }

void render_thread_t::ecps_gui_t::settings_group_begin() {
    if (!lantern_style) {
      gui::indent(settings_space(2.f));
    }
  }

void render_thread_t::ecps_gui_t::settings_group_end() {
    if (!lantern_style) {
      gui::unindent(settings_space(2.f));
    }
  }

bool render_thread_t::ecps_gui_t::action_row(const std::string& name, const char* button, bool on) {
    f32_t width = gui::calc_text_size(std::string(button).substr(0, std::string_view(button).find("##"))).x + gui::get_style().FramePadding.x * 2.f;
    f32_t start = gui::get_cursor_pos_x();
    f32_t avail = gui::get_content_region_avail().x;
    gui::align_text_to_frame_padding();
    gui::text(gui::fit_title(name, std::max(avail - width - 12.f, 30.f)));
    gui::same_line();
    gui::set_cursor_pos_x(start + std::max(avail - width, 0.f));
    return on ? gui::primary_button(button) : gui::button(button);
  }

void render_thread_t::ecps_gui_t::settings_section_icon(icon_e icon, const char* title) {
    if (gui::settings_filtering()) {
      return;
    }
    title = fan::tr(title);
    {
      // a faint line across, half way between the groups
      fan::vec2 line = gui::get_cursor_screen_pos() + fan::vec2(0.f, settings_space(1.f));
      gui::get_window_draw_list()->add_line(line, line + fan::vec2(gui::get_content_region_avail().x, 0.f), gui::tone::line, 1.f);
    }
    gui::dummy(fan::vec2(0, settings_space(2.f)));
    if (lantern_style) {
      // Lantern: just the name, small and grey, like a sidebar's group title
      f32_t size = gui::get_font_size() * 0.8f;
      fan::vec2 at = gui::get_cursor_screen_pos();
      gui::get_window_draw_list()->add_text(gui::get_font(), size, at, 0xff8c8c8cu, title);
      gui::dummy(fan::vec2(0, size + settings_space(0.5f)));
      return;
    }
    f32_t box = gui::get_frame_height() * 0.9f;
    fan::vec2 at = gui::get_cursor_screen_pos();
    auto* list = gui::get_window_draw_list();
    list->add_rect_filled(at, at + fan::vec2(box, box), accent_scaled(0.24f, 0x70), 5.f);
    gui::draw_icon(list, icon, at + fan::vec2(box, box) * 0.5f, box * 0.62f, accent_u32);
    f32_t text_x = at.x + box + 10.f;
    list->add_text(fan::vec2(text_x, at.y + (box - gui::get_font_size()) * 0.5f),
      gui::widget_palette.accent_text, title);
    f32_t line_x = text_x + gui::calc_text_size(title).x + 10.f;
    f32_t right = at.x + gui::get_content_region_avail().x;
    if (right > line_x + 4.f) {
      f32_t y = at.y + box * 0.5f;
      list->add_line(fan::vec2(line_x, y), fan::vec2(right, y), accent_alpha(accent_u32, 0x40), 1.f);
    }
    gui::dummy(fan::vec2(0, box + settings_space(2.f)));
  }

void render_thread_t::ecps_gui_t::settings_hint(const std::string& text_key) {
    if (gui::settings_filtering()) {
      return;
    }
    std::string text = fan::tr(text_key);
    // get_font_size is already the scaled size, get_font applies the scale again: undo it here or a text scale
    // above 1 makes every hint bigger than the row it belongs to
    gui::text_scale_t small(0.9f);
    // close under its row and in line with the labels, in the dim colour: a see-through one came out almost white
    gui::set_cursor_pos_y(gui::get_cursor_pos_y() - gui::get_style().ItemSpacing.y * 0.5f);
    gui::text_wrapped_disabled(text);
  }

void render_thread_t::ecps_gui_t::settings_warning(const std::string& text_key) {
    if (gui::settings_filtering()) {
      return;
    }
    std::string text = fan::tr(text_key);
    gui::text_scale_t small(0.9f);
    // the colour goes to text() itself: text(std::string) takes fan's overload that sets white, over a pushed colour
    fan::color warm(1.f, 0.6f, 0.2f, 1.f);
    gui::push_text_wrap_pos(0.f);
    gui::text(warm, text);
    gui::pop_text_wrap_pos();
    gui::dummy(fan::vec2(0, settings_space(1.f)));
  }

bool render_thread_t::ecps_gui_t::settings_fold(const char* title, bool* open) {
    // searching: what is folded away is searched too, without its strip
    if (gui::settings_filtering()) {
      return true;
    }
    gui::dummy(fan::vec2(0, 2.f));
    f32_t height = gui::get_frame_height();
    f32_t width = gui::get_content_region_avail().x;
    fan::vec2 at = gui::get_cursor_screen_pos();
    gui::push_id(title);
    if (gui::invisible_button("##fold", fan::vec2(width, height))) {
      *open = !*open;
    }
    gui::pop_id();
    bool hovered = gui::is_item_hovered();
    auto* list = gui::get_window_draw_list();
    if (hovered) {
      list->add_rect_filled(at, at + fan::vec2(width, height), gui::tone::hover, 6.f);
    }
    f32_t size = gui::get_font_size() * 0.3f;
    fan::vec2 center = at + fan::vec2(16.f, height * 0.5f);
    if (*open) {
      list->add_triangle_filled(center + fan::vec2(-size, -size * 0.55f), center + fan::vec2(size, -size * 0.55f),
        center + fan::vec2(0, size * 0.75f), accent_u32);
    }
    else {
      list->add_triangle_filled(center + fan::vec2(-size * 0.55f, -size), center + fan::vec2(-size * 0.55f, size),
        center + fan::vec2(size * 0.75f, 0), accent_u32);
    }
    list->add_text(at + fan::vec2(32.f, (height - gui::get_font_size()) * 0.5f), hovered ? gui::widget_palette.text_hot : gui::widget_palette.text, title);
    return *open;
  }