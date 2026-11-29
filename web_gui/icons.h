// The client's icons, drawn with lines and shapes so they stay sharp at any size. Mirrors client/gui/widgets.h.
#pragma once

namespace web_icons {

  // ---- icons, drawn with lines and shapes so they stay sharp at any size ------------------------------------
  // (colours are linear, the window shows them through sRGB: small numbers look lighter on screen)
  enum class icon_e { gear, fullscreen, exit_fullscreen, plus, server, leave, join, refresh, send_file, eye, monitor, stop, chat, copy, download, users, close, reply, pin, edit, trash, speaker, speaker_muted, mic, mic_muted, chip, palette, lock, camera, phone };

  // an icon in a box of `size` around `c`. grow makes every line and dot thicker, for a dark outline drawn under it
  inline void draw(gui::draw_list_t* list, icon_e icon, fan::vec2 c, f32_t size, std::uint32_t color, f32_t grow = 0.f) {
    f32_t h = size * 0.5f;
    f32_t t = std::max(1.5f, size * 0.09f) + grow * 2.f;
    auto P = [&](f32_t x, f32_t y) { return c + fan::vec2(x * h, y * h); };
    auto line = [&](fan::vec2 a, fan::vec2 b, f32_t thickness = -1.f) { list->AddLine(a, b, color, thickness < 0 ? t : thickness + grow * 2.f); };
    auto dot = [&](fan::vec2 at, f32_t radius) { list->AddCircleFilled(at, radius + grow, color, 16); };
    auto arrow_head = [&](fan::vec2 tip, fan::vec2 dir) {
      fan::vec2 side(-dir.y, dir.x);
      line(tip, tip - dir * (h * 0.42f) + side * (h * 0.38f));
      line(tip, tip - dir * (h * 0.42f) - side * (h * 0.38f));
    };
    switch (icon) {
      case icon_e::gear: {
        list->AddCircle(c, h * 0.5f, color, 24, h * 0.3f + grow * 2.f);
        for (int i = 0; i < 8; ++i) {
          f32_t a = i * 3.14159265f / 4.f;
          fan::vec2 d(std::cos(a), std::sin(a));
          line(c + d * (h * 0.55f), c + d * (h * 0.92f), h * 0.26f);
        }
        break;
      }
      case icon_e::fullscreen:
      case icon_e::exit_fullscreen: {
        bool out = icon == icon_e::fullscreen;
        for (int sx = -1; sx <= 1; sx += 2) {
          for (int sy = -1; sy <= 1; sy += 2) {
            fan::vec2 corner = out ? P(sx * 0.82f, sy * 0.82f) : P(sx * 0.3f, sy * 0.3f);
            f32_t len = h * 0.45f * (out ? -1.f : 1.f);
            line(corner, corner + fan::vec2(sx * len, 0));
            line(corner, corner + fan::vec2(0, sy * len));
          }
        }
        break;
      }
      case icon_e::plus:
        line(P(-0.75f, 0), P(0.75f, 0));
        line(P(0, -0.75f), P(0, 0.75f));
        break;
      case icon_e::server:
        list->AddRect(P(-0.82f, -0.8f), P(0.82f, -0.1f), color, h * 0.15f, 0, t);
        list->AddRect(P(-0.82f, 0.1f), P(0.82f, 0.8f), color, h * 0.15f, 0, t);
        dot(P(0.45f, -0.45f), h * 0.11f);
        dot(P(0.45f, 0.45f), h * 0.11f);
        break;
      case icon_e::leave:
        line(P(-0.05f, -0.82f), P(-0.8f, -0.82f));
        line(P(-0.8f, -0.82f), P(-0.8f, 0.82f));
        line(P(-0.8f, 0.82f), P(-0.05f, 0.82f));
        line(P(-0.3f, 0), P(0.88f, 0));
        arrow_head(P(0.88f, 0), fan::vec2(1, 0));
        break;
      case icon_e::join:
        line(P(0.05f, -0.82f), P(0.8f, -0.82f));
        line(P(0.8f, -0.82f), P(0.8f, 0.82f));
        line(P(0.8f, 0.82f), P(0.05f, 0.82f));
        line(P(-0.88f, 0), P(0.35f, 0));
        arrow_head(P(0.35f, 0), fan::vec2(1, 0));
        break;
      case icon_e::refresh: {
        f32_t r = h * 0.68f;
        f32_t a0 = 3.14159265f * 0.15f, a1 = 3.14159265f * 1.72f;
        list->PathArcTo(c, r, a0, a1, 24);
        list->PathStroke(color, 0, t);
        fan::vec2 e = c + fan::vec2(std::cos(a1), std::sin(a1)) * r;
        fan::vec2 tangent(-std::sin(a1), std::cos(a1));
        fan::vec2 normal(std::cos(a1), std::sin(a1));
        list->AddTriangleFilled(e + tangent * (h * 0.38f), e + normal * (h * 0.34f + grow), e - normal * (h * 0.34f + grow), color);
        break;
      }
      case icon_e::send_file:
        list->PathLineTo(P(-0.62f, -0.88f));
        list->PathLineTo(P(0.22f, -0.88f));
        list->PathLineTo(P(0.62f, -0.48f));
        list->PathLineTo(P(0.62f, 0.88f));
        list->PathLineTo(P(-0.62f, 0.88f));
        list->PathStroke(color, 1, t);
        line(P(0, 0.52f), P(0, -0.28f));
        arrow_head(P(0, -0.28f), fan::vec2(0, -1));
        break;
      case icon_e::eye:
        list->AddBezierQuadratic(P(-0.95f, 0), P(0, -0.95f), P(0.95f, 0), color, t, 16);
        list->AddBezierQuadratic(P(-0.95f, 0), P(0, 0.95f), P(0.95f, 0), color, t, 16);
        dot(c, h * 0.27f);
        break;
      case icon_e::monitor:
        list->AddRect(P(-0.9f, -0.78f), P(0.9f, 0.42f), color, h * 0.12f, 0, t);
        line(P(0, 0.42f), P(0, 0.72f));
        line(P(-0.42f, 0.78f), P(0.42f, 0.78f));
        line(P(0, 0.18f), P(0, -0.48f));
        arrow_head(P(0, -0.48f), fan::vec2(0, -1));
        break;
      case icon_e::stop:
        list->AddRectFilled(P(-0.5f, -0.5f), P(0.5f, 0.5f), color, h * 0.12f);
        break;
      case icon_e::copy:
        // two sheets: the front one whole, the back one's top and right edges
        list->AddRect(P(-0.8f, -0.4f) - fan::vec2(grow, grow), P(0.3f, 0.9f) + fan::vec2(grow, grow), color, h * 0.18f, 0, t);
        line(P(-0.35f, -0.85f), P(0.75f, -0.85f));
        line(P(0.75f, -0.85f), P(0.75f, 0.45f));
        break;
      case icon_e::chat:
        // a speech bubble with its tail down-left and three dots
        list->AddRect(P(-0.85f, -0.72f) - fan::vec2(grow, grow), P(0.85f, 0.42f) + fan::vec2(grow, grow), color, h * 0.32f, 0, t);
        line(P(-0.42f, 0.42f), P(-0.62f, 0.86f));
        line(P(-0.62f, 0.86f), P(-0.02f, 0.42f));
        dot(P(-0.4f, -0.15f), h * 0.1f);
        dot(P(0.f, -0.15f), h * 0.1f);
        dot(P(0.4f, -0.15f), h * 0.1f);
        break;
      case icon_e::reply:
        // an arrow turning back: left along the top, then down and round to the right
        line(P(-0.62f, -0.2f), P(0.15f, -0.2f));
        list->AddBezierQuadratic(P(0.15f, -0.2f), P(0.82f, -0.2f), P(0.82f, 0.45f), color, t + grow * 2.f, 12);
        arrow_head(P(-0.7f, -0.2f), fan::vec2(-1, 0));
        break;
      case icon_e::pin:
        // a push pin: round head, short body, needle
        dot(P(0.22f, -0.38f), h * 0.36f);
        line(P(0.05f, -0.1f), P(-0.45f, 0.4f), t * 1.5f);
        line(P(-0.45f, 0.4f), P(-0.8f, 0.8f), t * 0.7f);
        break;
      case icon_e::edit:
        // a pencil on the diagonal, with its tip at the lower left
        line(P(-0.3f, 0.3f), P(0.62f, -0.62f), t * 2.2f);
        list->AddTriangleFilled(P(-0.82f, 0.82f), P(-0.58f, 0.22f), P(-0.22f, 0.58f), color);
        break;
      case icon_e::trash:
        // lid with a handle, and a bin under it
        line(P(-0.72f, -0.48f), P(0.72f, -0.48f));
        line(P(-0.24f, -0.48f), P(-0.24f, -0.74f));
        line(P(-0.24f, -0.74f), P(0.24f, -0.74f));
        line(P(0.24f, -0.74f), P(0.24f, -0.48f));
        list->AddRect(P(-0.5f, -0.3f) - fan::vec2(grow, grow), P(0.5f, 0.82f) + fan::vec2(grow, grow), color, h * 0.12f, 0, t);
        line(P(-0.16f, -0.02f), P(-0.16f, 0.6f));
        line(P(0.16f, -0.02f), P(0.16f, 0.6f));
        break;
      case icon_e::close:
        // a cross of two lines, centred in its box and drawn as shapes, so it stays sharp at any size
        line(P(-0.5f, -0.5f), P(0.5f, 0.5f));
        line(P(0.5f, -0.5f), P(-0.5f, 0.5f));
        break;
      case icon_e::users:
        // a head over rounded shoulders
        dot(P(0, -0.42f), h * 0.3f);
        list->PathLineTo(P(-0.78f, 0.82f));
        list->PathBezierQuadraticCurveTo(P(-0.78f, 0.1f), P(0, 0.1f));
        list->PathBezierQuadraticCurveTo(P(0.78f, 0.1f), P(0.78f, 0.82f));
        list->PathStroke(color, 0, t);
        break;
      case icon_e::download: {
        // a thick arrow down into an open tray: an update to get
        fan::vec2 g(grow, grow);
        list->AddRectFilled(P(-0.19f, -0.95f) - g, P(0.19f, -0.08f) + g, color, h * 0.06f);
        list->AddTriangleFilled(P(-0.56f - grow / h, -0.16f - grow / h), P(0.56f + grow / h, -0.16f - grow / h),
          P(0, 0.42f + grow / h), color);
        list->PathLineTo(P(-0.86f, 0.12f));
        list->PathLineTo(P(-0.86f, 0.86f));
        list->PathLineTo(P(0.86f, 0.86f));
        list->PathLineTo(P(0.86f, 0.12f));
        list->PathStroke(color, 0, t * 1.25f);
        break;
      }
      case icon_e::speaker:
      case icon_e::speaker_muted: {
        // a speaker box with its cone opening to the right, and sound leaving it
        list->PathLineTo(P(-0.85f, -0.22f));
        list->PathLineTo(P(-0.45f, -0.22f));
        list->PathLineTo(P(0.02f, -0.62f));
        list->PathLineTo(P(0.02f, 0.62f));
        list->PathLineTo(P(-0.45f, 0.22f));
        list->PathLineTo(P(-0.85f, 0.22f));
        list->PathStroke(color, 1, t);
        if (icon == icon_e::speaker_muted) {
          line(P(0.3f, -0.32f), P(0.82f, 0.32f));
          line(P(0.3f, 0.32f), P(0.82f, -0.32f));
        }
        else {
          list->PathArcTo(P(0.12f, 0), h * 0.36f, -0.9f, 0.9f, 12);
          list->PathStroke(color, 0, t);
          list->PathArcTo(P(0.12f, 0), h * 0.66f, -0.75f, 0.75f, 16);
          list->PathStroke(color, 0, t);
        }
        break;
      }
      case icon_e::mic:
      case icon_e::mic_muted: {
        // a capsule head, a holder around its bottom and a small stand
        list->AddRect(P(-0.28f, -0.85f), P(0.28f, -0.05f), color, h * 0.28f, 0, t);
        list->PathArcTo(P(0, 0.05f), h * 0.5f, 0.f, 3.14159265f, 16);
        list->PathStroke(color, 0, t);
        line(P(0, 0.55f), P(0, 0.82f));
        line(P(-0.32f, 0.82f), P(0.32f, 0.82f));
        if (icon == icon_e::mic_muted) {
          line(P(-0.62f, -0.62f), P(0.62f, 0.62f));
        }
        break;
      }
      case icon_e::chip: {
        list->AddRect(P(-0.5f, -0.5f) - fan::vec2(grow, grow), P(0.5f, 0.5f) + fan::vec2(grow, grow), color, h * 0.12f, 0, t);
        list->AddRect(P(-0.18f, -0.18f), P(0.18f, 0.18f), color, h * 0.05f, 0, t * 0.8f);
        for (int i = -1; i <= 1; ++i) {
          f32_t p = i * 0.33f;
          line(P(p, -0.82f), P(p, -0.5f));
          line(P(p, 0.5f), P(p, 0.82f));
          line(P(-0.82f, p), P(-0.5f, p));
          line(P(0.5f, p), P(0.82f, p));
        }
        break;
      }
      case icon_e::palette:
        list->AddCircle(c, h * 0.68f, color, 20, t);
        dot(P(-0.3f, -0.26f), h * 0.13f);
        dot(P(0.04f, -0.4f), h * 0.13f);
        dot(P(0.34f, -0.08f), h * 0.13f);
        dot(P(-0.06f, 0.34f), h * 0.13f);
        break;
      case icon_e::lock: {
        list->AddRect(P(-0.6f, -0.05f), P(0.6f, 0.85f), color, h * 0.12f, 0, t);
        list->PathArcTo(P(0, -0.05f), h * 0.42f, 3.14159265f, 2.f * 3.14159265f, 16);
        list->PathStroke(color, 0, t);
        dot(P(0, 0.36f), h * 0.1f);
        line(P(0, 0.36f), P(0, 0.52f), t * 0.8f);
        break;
      }
      case icon_e::camera: {
        // a camcorder body and the cone of its lens
        list->AddRect(P(-0.85f, -0.4f), P(0.25f, 0.4f), color, h * 0.16f, 0, t);
        list->AddTriangleFilled(P(0.25f, -0.35f), P(0.85f, 0), P(0.25f, 0.35f), color);
        dot(P(-0.55f, 0), h * 0.1f);
        break;
      }
      case icon_e::phone: {
        // a phone: a rounded screen and its speaker line
        list->AddRect(P(-0.36f, -0.85f), P(0.36f, 0.85f), color, h * 0.18f, 0, t);
        line(P(-0.15f, 0.6f), P(0.15f, 0.6f), t * 0.8f);
        dot(P(0, -0.62f), h * 0.06f);
        break;
      }
    }
  }


inline void draw_outlined(gui::draw_list_t* list, icon_e icon, fan::vec2 c, f32_t size, std::uint32_t color) {
  draw(list, icon, c, size, 0xc8000000u, 1.6f);
  draw(list, icon, c, size, color);
}

inline bool button(const char* id, icon_e icon, std::string_view tooltip, f32_t size = 0.f,
  gui::icon_button_style_t style = gui::icon_button_style_t::plain) {
  return gui::icon_button(id, tooltip, size, style, [=](gui::draw_list_t* list, fan::vec2 c, f32_t s, std::uint32_t color,
    bool outlined) {
    if (outlined) {
      draw_outlined(list, icon, c, s, color);
    }
    else {
      draw(list, icon, c, s, color);
    }
  });
}

} // namespace web_icons
