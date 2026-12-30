// Stream overlay implementation, out of line.
#include "gui_std.h" // precompiled, first
#include "ecps_app.h"
#include <cmath>
#if defined(_WIN32)
  #include <xtimec.h>
#endif

// here and not in app_state.cpp: the compositor's timing needs dwmapi.h, which the core module can't include
void display_phase_t::on_draw(std::uint64_t now) {
  std::uint64_t gap = last_draw_ns ? now - last_draw_ns : 0;
  last_draw_ns = now;
  if (!gap || gap > 50'000'000ull) {
    draw_period_ns = 0.0;
    anchor_ns = 0;
    steady_draws = 0;
    return;
  }
  // a missed refresh is a gap of two, it says nothing of the refresh
  if (!draw_period_ns) {
    draw_period_ns = (double)gap;
  }
  else if (std::abs((double)gap - draw_period_ns) < draw_period_ns / 4) {
    draw_period_ns = draw_period_ns * 0.98 + (double)gap * 0.02;
  }
  std::uint64_t period = (std::uint64_t)draw_period_ns;
  if (!anchor_ns) {
    anchor_ns = now;
    return;
  }
  // where this draw should be on the grid: the next refresh after the last one, skipping missed ones. The grid moves
  // only an eighth of the way to each draw, a draw that woke late doesn't move it
  std::uint64_t predicted = anchor_ns + period;
  while (predicted + period / 2 < now) {
    predicted += period;
  }
  std::int64_t error = (std::int64_t)(now - predicted);
  if (error > (std::int64_t)period / 3 || -error > (std::int64_t)period / 3) {
    anchor_ns = now;
    steady_draws = 0;
    return;
  }
  anchor_ns = predicted + error / 8;
  if (++steady_draws > 60) {
    steady_draws = 60;
    grid_anchor_ns.store(anchor_ns, std::memory_order_relaxed);
    grid_period_ns.store(period, std::memory_order_relaxed);
    grid_at_ns.store(now, std::memory_order_relaxed);
  }
}

void display_phase_t::on_published(std::uint64_t now, std::uint64_t due) {
#if defined(_WIN32)
  bool timed = due && now >= due && now - due < 50'000'000ull;
  if (!timed) {
    seen = 0;
    c = s = 0.0;
    locked_hz.store(0.f, std::memory_order_relaxed);
    return;
  }
  lag_ns = seen ? lag_ns * 0.95 + (double)(now - due) * 0.05 : (double)(now - due);
  std::uint64_t ready = due + (std::uint64_t)lag_ns;
  // In front: the window's draws, a frame ready before a draw is shown at the refresh after it, so frames should be
  // ready half a refresh away from the draws. Behind other windows the window draws when a frame is ready: the
  // compositor's refreshes, frames ready about 1.5 ms before the middle of a refresh (the draw and the compositor
  // take that) are furthest from going to the neighbouring one
  std::uint64_t period_ns_now = 0, grid_ns = 0;
  double target = 0.0;
  bool draws = false;
  if (std::uint64_t at = grid_at_ns.load(std::memory_order_relaxed); at && now - at < 200'000'000ull) {
    period_ns_now = grid_period_ns.load(std::memory_order_relaxed);
    grid_ns = grid_anchor_ns.load(std::memory_order_relaxed);
    target = (double)period_ns_now / 2.0;
    draws = true;
  }
  else {
    // the compositor's timing, asked again twice a second (it is a system call)
    if (!period_ns || now - timing_at > 500'000'000ull) {
      timing_at = now;
      period_ns = 0;
      DWM_TIMING_INFO info{};
      info.cbSize = sizeof(info);
      // the timer's ticks per second, as steady_clock reads them (it is the same timer)
      std::uint64_t f = (std::uint64_t)_Query_perf_frequency();
      if (DwmGetCompositionTimingInfo(nullptr, &info) >= 0 && f) {
        auto to_ns = [f](std::uint64_t q) { return q / f * 1'000'000'000ull + q % f * 1'000'000'000ull / f; };
        std::uint64_t p = to_ns(info.qpcRefreshPeriod);
        if (p >= 2'000'000ull && p <= 50'000'000ull) {
          period_ns = p;
          vblank_ns = to_ns(info.qpcVBlank);
        }
      }
    }
    period_ns_now = period_ns;
    grid_ns = vblank_ns;
    target = (double)period_ns_now / 2.0 - 1'500'000.0;
  }
  if (!period_ns_now) {
    return;
  }
  // a change of source (window brought to front or sent back) starts the measuring over
  if (draws != by_draws.load(std::memory_order_relaxed)) {
    by_draws.store(draws, std::memory_order_relaxed);
    seen = 0;
    c = s = 0.0;
  }
  std::int64_t period = (std::int64_t)period_ns_now;
  std::int64_t phase = ((std::int64_t)(ready - grid_ns)) % period;
  if (phase < 0) {
    phase += period;
  }
  constexpr double tau = 6.283185307179586;
  double angle = tau * (double)phase / (double)period;
  c = c * 0.97 + std::cos(angle) * 0.03;
  s = s * 0.97 + std::sin(angle) * 0.03;
  if (++seen < 90) {
    return;
  }
  seen = 90;
  // the frames' place among the refreshes moves about: the stream and the screen don't divide evenly
  if (std::hypot(c, s) < 0.4) {
    locked_hz.store(0.f, std::memory_order_relaxed);
    return;
  }
  double mean = std::atan2(s, c) / tau * (double)period;
  double error = std::remainder(target - mean, (double)period);
  std::int64_t offset = offset_ns.load(std::memory_order_relaxed) + (std::int64_t)(error * 0.02);
  // within a refresh and a half (a delay that small); moving past it skips or repeats one frame, once
  if (offset < 0) {
    offset += period;
  }
  else if (offset > period * 3 / 2) {
    offset -= period;
  }
  offset_ns.store(offset, std::memory_order_relaxed);
  locked_hz.store((float)(1e9 / (double)period), std::memory_order_relaxed);
#else
  (void)now;
  (void)due;
#endif
}

bool render_thread_t::ecps_gui_t::people_shown() const {
    return people_on && ecps_backend.is_channel_joined(selected_channel_id) &&
      ecps_backend.channel_sessions.contains((std::uint32_t)selected_channel_id.i);
  }

f32_t render_thread_t::ecps_gui_t::people_bar_height() const {
    if (!people_shown() || people_shape != people_bar || people_dragging) {
      return 0.f;
    }
    gui::text_scale_t small(people_text * people_scale);
    f32_t font = gui::get_font_size();
    return std::round(font * 1.5f) + std::round(font * 0.35f) * 2.f;
  }

void render_thread_t::ecps_gui_t::set_people_shape(int shape) {
    people_on = shape >= 0;
    if (people_on) {
      people_shape = shape;
      if (shape != people_bar) {
        people_floating = shape;
      }
    }
    save_ui_config();
  }

void render_thread_t::ecps_gui_t::render_people(fan::vec2 area_min, fan::vec2 area_max, bool docked) {
    if (!people_shown()) {
      people_dragging = false;
      return;
    }
    auto& io = gui::get_io();
    auto& sessions = ecps_backend.channel_sessions[(std::uint32_t)selected_channel_id.i];
    auto sharing = ecps_backend.streamers_of(selected_channel_id);
    auto in_voice = ecps_backend.voice_members_of(selected_channel_id);
    auto among = [](const auto& ids, std::uint32_t id) { return std::find(ids.begin(), ids.end(), id) != ids.end(); };
    int shape = people_dragging && people_shape == people_bar ? people_floating : people_shape;
    bool column = shape == people_list;
    fan::vec2 before = gui::get_cursor_screen_pos();
    // beside a side panel that slid out over the stream, not under it
    if (area_max.x - area_min.x > side_cover_left + side_cover_right + 120.f) {
      area_min.x += side_cover_left;
      area_max.x -= side_cover_right;
    }
    fan::vec2 area = area_max - area_min;

    struct person_t {
      std::uint32_t id;
      std::string name, shown;
      f32_t width;
      fan::vec2 at;
      bool me;
    };
    std::vector<person_t> people;
    fan::vec2 at, size;
    f32_t height = 0.f;
    bool open_menu = false, open_volume = false;
    {
      gui::text_scale_t small(people_text * people_scale);
      f32_t font = gui::get_font_size();
      f32_t picture = std::round(font * 1.5f), pad = std::round(font * 0.35f), gap = std::round(font * 0.9f), grip = std::round(font * 1.4f);
      height = picture + pad * 2.f;
      f32_t step = picture + pad;
      f32_t margin = docked || shape != people_bar ? 0.f : 8.f; // floating it goes right into a corner
      // who fits, the rest is a number at the end
      fan::vec2 room = area - fan::vec2(margin * 2.f + pad * 2.f + grip + font * 2.f, margin * 2.f + pad * 2.f);
      fan::vec2 used = 0.f;
      std::size_t left_out = 0;
      for (const auto& session : sessions) {
        person_t person{(std::uint32_t)session.session_id.i, session.username};
        person.me = session.session_id.i == ecps_backend.session_id.i;
        person.shown = people_names ? gui::fit_title(session.username, font * 9.f) : std::string();
        person.width = picture + (people_names ? std::round(font * 0.4f) + gui::calc_text_size(person.shown).x : 0.f);
        bool fits = column ? used.y + step * 2.f <= room.y || people.empty() : used.x + gap + person.width <= room.x || people.empty();
        if (left_out || !fits) {
          ++left_out;
          continue;
        }
        if (column) {
          person.at = fan::vec2(0.f, used.y);
          used = fan::vec2(std::max(used.x, person.width), used.y + step);
        }
        else {
          person.at = fan::vec2(used.x + (people.empty() ? 0.f : gap), 0.f);
          used = fan::vec2(person.at.x + person.width, step);
        }
        people.push_back(std::move(person));
      }
      std::string more = left_out ? "+" + std::to_string(left_out) : std::string();
      fan::vec2 more_at = column ? fan::vec2(0.f, used.y) : fan::vec2(used.x + gap, 0.f);
      if (left_out) {
        f32_t width = gui::calc_text_size(more).x;
        used = column ? fan::vec2(std::max(used.x, width), used.y + step) : fan::vec2(more_at.x + width, step);
      }
      size = fan::vec2(grip + used.x + pad * 2.f, used.y + pad);

      // its place: along an edge, or where it was dragged (0 to 1 over the room there is, so it stays at an edge)
      fan::vec2 inside = area_min + margin;
      fan::vec2 free(std::max(area.x - margin * 2.f - size.x, 0.f), std::max(area.y - margin * 2.f - size.y, 0.f));
      f32_t content_x = 0.f;
      fan::vec2 box = size; // around the names, as a bar too: a strip over the whole width looked like a part of the window
      if (people_dragging) {
        at = fan::vec2(io.MousePos) - fan::vec2(std::clamp(people_grab.x, 0.f, size.x), std::clamp(people_grab.y, 0.f, size.y));
        at = fan::vec2(std::clamp(at.x, inside.x, inside.x + free.x), std::clamp(at.y, inside.y, inside.y + free.y));
      }
      else if (docked) {
        at = area_min;
        content_x = std::max(std::round((area.x - size.x) * 0.5f), 0.f);
        box = size;
        size = area;
      }
      else if (shape == people_bar) {
        // full screen: the picture keeps the whole screen, the bar lies over its edge
        at = fan::vec2(inside.x + free.x * 0.5f, people_bottom ? inside.y + free.y : std::max(inside.y, autohide_bar_bottom + 4.f));
      }
      else {
        at = inside + free * people_at;
      }
      at = fan::vec2(std::round(at.x), std::round(at.y));

      // let go at the top or bottom edge it is a bar there, anywhere else it floats
      // Only with the mouse at the very edge: a whole row's height of it kept the list from being put near the top
      f32_t edge = std::round(font * 0.5f);
      bool at_top = io.MousePos.y < area_min.y + edge, at_bottom = io.MousePos.y > area_max.y - edge;
      bool was_dragging = people_dragging;
      if (people_dragging) {
        if (at_top || at_bottom) {
          f32_t y = at_top ? area_min.y : area_max.y - 3.f;
          gui::get_foreground_draw_list()->add_rect_filled(fan::vec2(area_min.x, y), fan::vec2(area_max.x, y + 3.f), gui::widget_palette.accent_hover);
        }
        if (!io.MouseDown[0]) {
          people_dragging = false;
          people_shape = at_top || at_bottom ? people_bar : people_floating;
          people_bottom = at_bottom;
          if (people_shape != people_bar) {
            people_at = fan::vec2((at.x - inside.x) / std::max(free.x, 1.f), (at.y - inside.y) / std::max(free.y, 1.f));
          }
          save_ui_config();
        }
      }

      gui::set_cursor_screen_pos(at);
      gui::push_style_var(gui::style_var_window_padding, fan::vec2(0.f, 0.f));
      gui::set_next_window_bg_alpha(0.f);
      gui::begin_child("##people", size, false, gui::window_flags_no_scrollbar | gui::window_flags_no_scroll_with_mouse);
      gui::pop_style_var();
      bool clicked = gui::invisible_button("##people_hit", size);
      bool hovered = gui::is_item_hovered();
      if (gui::is_item_active() && !people_dragging && !was_dragging && gui::is_mouse_dragging(0, 4.f)) {
        people_dragging = true;
        // from where it was pressed: a quick start of the drag otherwise left the list behind the mouse
        people_grab = fan::vec2(io.MousePos) - fan::vec2(gui::get_mouse_drag_delta(0, 0.f)) - at - fan::vec2(content_x, 0.f);
      }
      if (hovered && io.MouseWheel != 0.f) {
        people_scale = std::clamp(people_scale * std::pow(1.1f, io.MouseWheel), 0.7f, 2.f);
        save_ui_config();
      }
      auto* list = gui::get_window_draw_list();
      if (theme.people_opacity > 0.f) {
        fan::vec2 a = at + fan::vec2(content_x, 0.f);
        std::uint32_t alpha = (std::uint32_t)(255.f * theme.people_opacity);
        list->add_rect_filled(a, a + box, (alpha << 24) | 0x00101010u, std::min(height * 0.5f, font * 0.8f));
      }
      // a dark edge keeps the names readable on a bright picture
      auto outlined = [&](fan::vec2 p, std::uint32_t color, const char* text) {
        for (fan::vec2 by : {fan::vec2(-1.f, 0.f), fan::vec2(1.f, 0.f), fan::vec2(0.f, -1.f), fan::vec2(0.f, 1.f)}) {
          list->add_text(p + by, 0xb0000000u, text);
        }
        list->add_text(p, color, text);
      };
      // some room around the names: dragged and right-clicked there without hitting a person. Near an edge without a
      // box it is at the other side, the names come right to the edge (3 px for the dot and the ring of who speaks)
      fan::vec2 spare(pad * 2.f + grip, pad * 2.f), part = 0.5f;
      if (theme.people_opacity <= 0.f && !docked && shape != people_bar) {
        part = fan::vec2(free.x > 0.f ? (at.x - inside.x) / free.x : 0.5f, free.y > 0.f ? (at.y - inside.y) / free.y : 0.5f);
        part = fan::vec2(std::clamp(part.x, 0.f, 1.f), std::clamp(part.y, 0.f, 1.f));
      }
      f32_t least = std::min(3.f, pad);
      fan::vec2 content = at + fan::vec2(content_x + std::round(least + (spare.x - least * 2.f) * part.x), std::round(least + (spare.y - least * 2.f) * part.y));

      const person_t* under = nullptr;
      for (const auto& person : people) {
        fan::vec2 p = content + person.at;
        bool shares = among(sharing, person.id), speaks_here = among(in_voice, person.id);
        bool watched = shares && watch_active && !watch_nobody && !own_in_view() &&
          watch_channel == (std::uint32_t)selected_channel_id.i && watch_source == person.id;
        if (hovered && gui::is_mouse_hovering_rect(p, p + fan::vec2(person.width, picture))) {
          under = &person;
        }
        draw_avatar(list, p, ecps_backend.profile_of_session(person.id), person.name, picture, person.me);
        fan::vec2 middle = p + picture * 0.5f;
        // fast up, slow down, like in the user list
        f32_t target = speaks_here ? voice_chat.talk_level(person.id) : 0.f;
        f32_t& level = people_levels[person.id];
        f32_t dt = std::min(io.DeltaTime, 0.1f);
        level = target > level ? level + (target - level) * std::min(dt * 30.f, 1.f) : std::max(target, level - dt * 2.5f);
        if (level > 0.02f) {
          std::uint32_t alpha = (std::uint32_t)(255.f * std::min(1.f, 0.6f + level * 1.3f));
          list->add_circle(middle, picture * 0.5f + 1.5f, (alpha << 24) | 0x0050e060u, 0, 2.f);
        }
        if (shares) {
          fan::vec2 dot = p + fan::vec2(picture * 0.88f, picture * 0.12f);
          list->add_circle_filled(dot, font * 0.29f, 0xff101010u, 0);
          list->add_circle_filled(dot, font * 0.2f, 0xff4040ffu, 0);
        }
        bool muted = speaks_here && (person.me ? voice_chat.muted.load() : voice_chat.deafened.load() || user_volume(person.name) <= 0.f ||
          ecps_backend.voice_muted_by_self(selected_channel_id, person.id));
        if (muted) {
          fan::vec2 corner = gui::icon_center(p + picture * 0.86f, font * 0.62f);
          list->add_circle_filled(corner, font * 0.42f, 0xff101010u, 0);
          gui::draw_icon(list, icon_e::mic_muted, corner, font * 0.62f, 0xff8080ffu);
        }
        if (people_names) {
          outlined(p + fan::vec2(picture + std::round(font * 0.4f), std::round((picture - font) * 0.5f)),
            watched ? gui::widget_palette.accent_hover : level > 0.02f ? 0xffffffffu : 0xffd0d0d0u, person.shown.c_str());
        }
      }
      if (left_out) {
        outlined(content + more_at + fan::vec2(0.f, std::round((picture - font) * 0.5f)), 0xffa0a0a0u, more.c_str());
      }

      bool under_shares = under && !under->me && among(sharing, under->id);
      if (clicked && !was_dragging && !people_dragging) {
        if (under_shares) {
          set_watch(selected_channel_id, under->id);
        }
        else if (under) {
          open_profile(0, under->id, true, under->name, under->me);
        }
        else {
          open_menu = true;
        }
      }
      if (hovered && fan::window::is_mouse_clicked(1)) {
        if (under && !under->me) {
          volume_user_session = under->id;
          volume_user_name = under->name;
          volume_user_value = user_volume(under->name);
          remove_user_asked = false;
          open_volume = true;
        }
        else {
          open_menu = true;
        }
      }
      if (hovered && under) {
        gui::set_mouse_cursor(gui::mouse_cursor_hand);
      }
      if (hovered && under && !people_dragging) {
        people_tip = under->name + "\n" + (under->me ? fan::tr("Click for your profile") : under_shares ? fan::tr("Click: watch. Right-click: volume, mute, send a file")
            : fan::tr("Click: profile. Right-click: volume, mute, send a file"));
      }
      else {
        people_tip.clear();
      }
    }
    // from here at the usual text size
    if (!people_tip.empty()) {
      gui::set_tooltip(people_tip);
    }
    if (open_volume) {
      gui::open_popup("##user_volume");
    }
    if (open_menu) {
      gui::open_popup("##people_menu");
    }
    render_user_volume_popup();
    if (gui::begin_popup("##people_menu")) {
      const char* shapes[] = {fan::tr("Bar at the edge"), fan::tr("Floating list"), fan::tr("Floating row")};
      for (int k = 0; k < 3; ++k) {
        if (gui::menu_item(shapes[k], {}, people_shape == k)) {
          set_people_shape(k);
        }
      }
      gui::separator();
      if (gui::menu_item(fan::tr("Show names"), {}, people_names)) {
        people_names = !people_names;
        save_ui_config();
      }
      if (gui::menu_item(fan::tr("Usual size"))) {
        people_scale = 1.f;
        save_ui_config();
      }
      if (gui::menu_item(fan::tr("Hide the people"))) {
        set_people_shape(-1);
      }
      gui::end_popup();
    }
    gui::end_child();
    gui::set_cursor_screen_pos(before);
  }

void render_thread_t::ecps_gui_t::render_stream_toolbar() {
    top_bar.render_stream_stats_overlay();
    // as a bar it has its own place beside the stream (render_stream_area)
    if (people_shape != people_bar || people_dragging) {
      render_people(gui::get_window_pos(), gui::get_window_pos() + gui::get_window_size(), false);
    }
    render_stream_top_overlay();
    auto& io = gui::get_io();
    fan::vec2 area_pos = gui::get_window_pos();
    fan::vec2 area_size = gui::get_window_size();
    f32_t frame_height = gui::get_frame_height();
    f32_t zone = frame_height * 3.f;

    // Moving the mouse anywhere over the stream view shows the bar, and it goes away when the mouse rests a moment.
    // Resting on the bar itself keeps it, so it doesn't vanish under a button. Moving over the side panels does nothing
    bool mouse_inside = io.MousePos.x >= area_pos.x && io.MousePos.x <= area_pos.x + area_size.x &&
      io.MousePos.y >= area_pos.y && io.MousePos.y <= area_pos.y + area_size.y;
    bool mouse_moved = io.MouseDelta.x != 0.f || io.MouseDelta.y != 0.f;
    bool mouse_on_bar = mouse_inside && io.MousePos.y >= area_pos.y + area_size.y - zone;
    bool mouse_near = mouse_inside && (mouse_moved || mouse_on_bar);
    auto now = std::chrono::steady_clock::now();
    // opening the side panel or a new unread message shows the bar for a moment, so its icons and the dot are seen,
    // but doesn't pin it: it goes away again after a while, and comes back when the mouse moves over the stream
    bool panel_open = stream_settings.show_in_stream_view;
    bool unread = chat_unread();
    static bool was_panel_open = false;
    static bool was_unread = false;
    bool just_changed = (panel_open && !was_panel_open) || (unread && !was_unread);
    was_panel_open = panel_open;
    was_unread = unread;
    // with no picture it hides too, like over a stream: it stayed up the whole time over the empty area
    if (mouse_near || just_changed || keep_stream_toolbar || mixer_requested || gui::is_popup_open("##stream_volume")) {
      toolbar_visible_until = now + std::chrono::milliseconds(1500);
    }
    f32_t target = now < toolbar_visible_until ? 1.f : 0.f;
  #if ecps_flicker_debug
    {
      static f32_t last_target = -1.f;
      if (target != last_target) {
        ecps_flick("toolbar {} (mouse near {}, moved {}, on bar {}, panel or unread {}, kept {}, mixer {})",
          target > 0.f ? "shown" : "hiding", mouse_near, mouse_moved, mouse_on_bar, just_changed, keep_stream_toolbar,
          mixer_requested);
        last_target = target;
      }
    }
  #endif
    toolbar_alpha += (target - toolbar_alpha) * std::min(1.f, io.DeltaTime * 14.f);
    if (target == 0.f && toolbar_alpha < 0.02f) {
      toolbar_alpha = 0.f;
      return; // not drawn, so nothing under it can be clicked by accident
    }

    gui::push_style_var(gui::style_var_alpha, std::max(toolbar_alpha, 0.02f));
    // the bar's own edge around the buttons counts too: without it the bar's bottom was cut by the end of the view
    f32_t dock_pad = std::round(frame_height * 0.3f);
    f32_t dock_top = area_size.y - frame_height - dock_pad - 12.f;
    f32_t y = dock_top + gui::get_scroll_y();
    // one bar in the middle, its buttons side by side: from the edges of a wide window they were far from each other.
    // The share button gets shorter ("Share"), then only its icon, when the area is narrow
    f32_t dock_fixed = dock_fixed_width > 0.f ? dock_fixed_width : frame_height * 9.f;
    f32_t share_room = area_size.x - 16.f - dock_pad * 2.f - dock_fixed;
    bool compact = false;
    f32_t button_width = gui::pill_button_width(stream_button_renderer_t::share_button_text(false));
    if (button_width > share_room) {
      compact = true;
      button_width = gui::pill_button_width(stream_button_renderer_t::share_button_text(true));
    }
    bool icon_only = button_width > share_room;
    if (icon_only) {
      button_width = gui::pill_button_width("");
    }
    // even that is too wide: the buttons close together without the lines between, then without the ones that matter
    // least, then smaller. The channels, sharing, the chat and the settings are always there
    bool narrow = button_width > share_room;
    bool show_mini = fan::window_t::moves_itself, show_volume = true, show_fullscreen = true;
    f32_t gap = 8.f, button = frame_height;
    f32_t dock_total = dock_fixed + button_width;
    if (narrow) {
      gap = 2.f;
      f32_t room = area_size.x - 16.f - dock_pad * 2.f;
      auto total = [&] {
        int count = 4 + show_mini + show_volume + show_fullscreen;
        return count * button + (count - 1) * gap;
      };
      for (bool* least : {&show_mini, &show_volume, &show_fullscreen}) {
        if (total() > room) {
          *least = false;
        }
      }
      if (total() > room) {
        button = std::max(18.f, std::floor((room - gap * 3.f) / 4.f));
      }
      button_width = button;
      dock_total = total();
    }
    f32_t dock_x = std::max(8.f + dock_pad, std::round((area_size.x - dock_total) * 0.5f));
    auto* dock_list = gui::get_window_draw_list();
    {
      fan::vec2 a(area_pos.x + dock_x - dock_pad, area_pos.y + dock_top - dock_pad);
      fan::vec2 b(a.x + dock_total + dock_pad * 2.f, a.y + frame_height + dock_pad * 2.f);
      dock_list->add_rect_filled(a, b, gui::with_style_alpha((bar_u32 & 0x00ffffffu) | 0xe0000000u), (b.y - a.y) * 0.5f);
      dock_list->add_rect(a, b, gui::with_style_alpha(0x20ffffffu), (b.y - a.y) * 0.5f, 0, 1.f);
    }
    // a faint line between the groups: what you hear and see, sharing, the panels and views
    auto dock_split = [&] {
      if (narrow) {
        gui::same_line(0, gap);
        return;
      }
      gui::same_line(0, 8.f);
      fan::vec2 at = gui::get_cursor_screen_pos();
      gui::dummy(fan::vec2(1.f, frame_height));
      dock_list->add_line(at + fan::vec2(0.f, frame_height * 0.22f), at + fan::vec2(0.f, frame_height * 0.78f), gui::with_style_alpha(0x30ffffffu), 1.f);
      gui::same_line(0, 8.f);
    };
    y += (frame_height - button) * 0.5f;
    gui::set_cursor_pos(fan::vec2(dock_x, y));
    if (gui::icon_button("##btn_channels", icon_e::server, panel_shown(side_channels) ? fan::tr("Hide the channels") : fan::tr("Show the channels"),
      button, icon_style_e::overlay)) {
      toggle_side_panel(side_channels);
    }
    if (panel_shown(side_channels)) {
      gui::active_mark(gui::get_item_rect_min(), gui::get_item_rect_max());
    }
    // the speaker sits by the channels, the panel and full screen icons come after the share button
    if (show_volume) {
      gui::same_line(0, gap);
    }
    fan::vec2 volume_at = gui::get_cursor_screen_pos();
    bool volume_muted = stream_settings.audio_volume <= 0.f;
    if (show_volume && gui::icon_button("##btn_stream_volume", volume_muted ? icon_e::speaker_muted : icon_e::speaker,
      volume_muted ? fan::tr("Unmute") : fan::tr("Mute"), button, icon_style_e::overlay)) {
      toggle_audio_volume();
    }
    if (show_volume && gui::is_item_hovered()) {
      // while it is already up, opening it again every frame restarted the popup and made the mixer flash
      if (!gui::is_popup_open("##stream_volume")) {
        gui::open_popup("##stream_volume");
      }
      stream_volume_popup_until = std::max(stream_volume_popup_until, std::chrono::steady_clock::now() + std::chrono::milliseconds(300));
    }
    if (mixer_requested) {
      mixer_requested = false;
      if (gui::is_popup_open("##stream_volume")) {
        stream_volume_popup_until = {};
      }
      else {
        gui::open_popup("##stream_volume");
        stream_volume_popup_until = std::chrono::steady_clock::now() + std::chrono::seconds(4);
      }
    }
    if (!narrow) {
      render_pen_button(frame_height);
      render_game_button(frame_height, 8.f);
      gui::same_line(0, 8.f);
      if (gui::icon_button("##btn_people", icon_e::users, people_on ? fan::tr("Hide the people") : fan::tr("Show the people small over the stream"),
        frame_height, icon_style_e::overlay)) {
        set_people_shape(people_on ? -1 : people_shape);
      }
      if (people_on) {
        gui::active_mark(gui::get_item_rect_min(), gui::get_item_rect_max());
      }
    }
    dock_split();
    if (icon_only) {
      bool sharing = ecps_backend.is_streaming_to_any_channel();
      auto target = stream_button_renderer_t::share_target();
      bool can_share = sharing || target.i != (uint16_t)-1;
      if (gui::pill_button("##share_toggle", sharing ? icon_e::stop : icon_e::monitor, "",
        stream_button_renderer_t::share_color(sharing, false), stream_button_renderer_t::share_color(sharing, true), can_share, button_width, button) && can_share) {
        stream_button_renderer_t::set_sharing(!sharing);
      }
      if (gui::is_item_hovered(gui::hovered_flags_allow_when_disabled)) {
        gui::set_tooltip(!can_share ? fan::tr("Join a channel first") : sharing ? fan::tr("Stop sharing") : fan::tr("Share screen"));
      }
    }
    else {
      stream_button_renderer_t::render_stream_toggle_button(selected_channel_id, fan::vec2(button_width, 0), compact);
    }

    dock_split();
    render_side_chat_button("##btn_chat", button);
    gui::same_line(0, gap);
    render_side_settings_button("##btn_settings", button);
    if (show_mini) {
      gui::same_line(0, gap);
      if (gui::icon_button("##btn_mini_player", icon_e::pin, fan::tr("Mini player: the stream alone, on top of other windows"), button, icon_style_e::overlay)) {
        set_mini_player(true);
      }
    }
    if (show_fullscreen) {
      gui::same_line(0, gap);
      if (gui::icon_button("##btn_fullscreen", icon_e::fullscreen, fan::tr("Full screen"), button, icon_style_e::overlay)) {
        set_fullscreen_stream(true);
      }
    }
    dock_width = gui::get_item_rect_max().x - (area_pos.x + dock_x);
    if (!narrow) {
      dock_fixed_width = std::max(1.f, dock_width - button_width);
    }
    gui::pop_style_var();
    render_stream_volume_popup(volume_at, frame_height);
  }

void render_thread_t::ecps_gui_t::render_stream_volume_popup(fan::vec2 icon_at, f32_t icon_size) {
    // the mixer: one tall bar per sound, side by side. Stream, voice chat, alerts, then each person in the voice chat.
    // A click on a name mutes it, another brings the level back; the value shows in the tooltip
    struct column_t {
      std::string label;
      std::string tip;
      f32_t value;
      int kind; // 0 stream, 1 voice, 2 alerts, 3 one person
      std::uint32_t session = 0;
    };
    std::vector<column_t> columns;
    columns.push_back({fan::tr("Stream"), fan::tr("Stream sound"), stream_settings.audio_volume, 0});
    columns.push_back({fan::tr("Voice"), fan::tr("Voice chat"), stream_settings.voice_volume, 1});
    columns.push_back({fan::tr("Alerts"), fan::tr("Message, join, leave, stream, disconnect and file offer sounds"), stream_settings.notify_volume, 2});
    int voice_channel = voice_chat.wanted_channel.load();
    if (voice_chat.is_active() && voice_channel >= 0) {
      ecps_backend_t::Protocol_ChannelID_t channel_id;
      channel_id.i = (decltype(channel_id.i))voice_channel;
      auto members = ecps_backend.voice_members_of(channel_id);
      auto sessions = ecps_backend.channel_sessions.find((std::uint32_t)voice_channel);
      if (sessions != ecps_backend.channel_sessions.end()) {
        for (const auto& session : sessions->second) {
          std::uint32_t id = (std::uint32_t)session.session_id.i;
          if (id == (std::uint32_t)ecps_backend.session_id.i || std::find(members.begin(), members.end(), id) == members.end()) {
            continue;
          }
          columns.push_back({session.username, session.username, user_volume(session.username), 3, id});
        }
      }
    }

    f32_t font = gui::get_font_size();
    // as wide as the longest name needs ("Stream" was cut to "Strea.."), a long username is still cut at 5 letters' room
    f32_t widest = 0.f;
    for (const auto& column : columns) {
      widest = std::max(widest, gui::calc_text_size(column.label).x);
    }
    f32_t column_width = std::clamp(widest + 14.f, std::max(46.f, font * 2.8f), font * 5.f);
    f32_t bar_height = std::clamp(font * 4.6f, 112.f, 150.f);
    f32_t label_height = font + 8.f;
    f32_t width = column_width * columns.size() + 8.f;
    f32_t height = bar_height + label_height;
    fan::vec2 pos(icon_at.x + icon_size * 0.5f - column_width * 0.5f - 4.f, icon_at.y - height - 8.f);
    pos.x = std::max(4.f, std::min(pos.x, gui::get_io().DisplaySize.x - width - 4.f));
    // only while the popup is there: a next-window position set for nothing would move the next window drawn
    if (gui::is_popup_open("##stream_volume")) {
      gui::set_next_window_pos(pos);
      gui::set_next_window_size(fan::vec2(width, height));
    }
    gui::push_style_var(gui::style_var_window_padding, fan::vec2(0.f, 0.f));
    bool open = gui::begin_popup("##stream_volume", gui::window_flags_no_move | gui::window_flags_no_saved_settings |
      gui::window_flags_no_title_bar | gui::window_flags_no_resize | gui::window_flags_no_scrollbar);
    gui::pop_style_var();
    if (!open) {
      return;
    }
    fan::vec2 at = gui::get_window_pos() + fan::vec2(4.f, 0.f);
    auto* list = gui::get_window_draw_list();
    std::uint32_t ink = gui::get_color_u32(gui::col_text);
    std::uint32_t dim_ink = gui::get_color_u32(gui::col_text_disabled);
    std::uint32_t track = gui::get_color_u32(gui::col_frame_bg);
    bool any_hovered = false;
    bool any_active = false;
    bool released = false;
    for (std::size_t i = 0; i < columns.size(); ++i) {
      auto& column = columns[i];
      f32_t x = at.x + column_width * i;
      gui::push_id((int)i);
      gui::set_cursor_screen_pos(fan::vec2(x, at.y));
      gui::invisible_button("##bar", fan::vec2(column_width, bar_height));
      bool hovered = gui::is_item_hovered();
      bool active = gui::is_item_active();
      f32_t top = at.y + 12.f;
      f32_t bottom = at.y + bar_height - 4.f;
      if (active) {
        f32_t t = 1.f - std::clamp((gui::get_io().MousePos.y - top) / (bottom - top), 0.f, 1.f);
        column.value = std::round(t * 200.f) / 100.f;
      }
      gui::set_cursor_screen_pos(fan::vec2(x, at.y + bar_height));
      bool label_clicked = gui::invisible_button("##label", fan::vec2(column_width, label_height));
      bool label_hovered = gui::is_item_hovered();
      gui::pop_id();
      if (label_clicked) {
        // mute, or back to the level it had
        f32_t* previous = column.kind == 0 ? &premute_audio_volume : column.kind == 1 ? &premute_voice_volume
          : column.kind == 2 ? &premute_notify_volume : &premute_user_volumes[column.label];
        if (column.value > 0.f) {
          *previous = column.value;
          column.value = 0.f;
        }
        else {
          column.value = *previous > 0.f ? *previous : 1.f;
        }
        released = true;
      }

      f32_t cx = x + column_width * 0.5f;
      f32_t bar = std::max(7.f, font * 0.32f);
      fan::vec2 a(cx - bar * 0.5f, top);
      fan::vec2 b(cx + bar * 0.5f, bottom);
      list->add_rect_filled(a, b, track, bar * 0.5f);
      f32_t t = std::clamp(column.value / 2.f, 0.f, 1.f);
      f32_t fill = b.y - (b.y - a.y) * t;
      if (t > 0.f) {
        list->add_rect_filled(fan::vec2(a.x, fill), b, accent_u32, bar * 0.5f);
      }
      // 100% marked beside the track
      f32_t unity = b.y - (b.y - a.y) * 0.5f;
      list->add_line(fan::vec2(a.x - 5.f, unity), fan::vec2(a.x - 2.f, unity), dim_ink, 1.f);
      f32_t knob = bar * (hovered || active ? 1.05f : 0.9f);
      list->add_circle_filled(fan::vec2(cx, fill), knob, 0xffffffffu, 20);

      // the name, cut to the column
      std::string text = column.label;
      f32_t room = column_width - 6.f;
      if (gui::calc_text_size(text).x > room) {
        while (!text.empty() && gui::calc_text_size(text + "..").x > room) {
          // a whole letter, not one byte of a longer one
          std::size_t cut = text.size() - 1;
          while (cut > 0 && ((unsigned char)text[cut] & 0xC0) == 0x80) {
            --cut;
          }
          text.resize(cut);
        }
        text += "..";
      }
      fan::vec2 text_size = gui::calc_text_size(text);
      list->add_text(fan::vec2(cx - text_size.x * 0.5f, at.y + bar_height + (label_height - text_size.y) * 0.5f - 2.f),
        column.value <= 0.f ? dim_ink : label_hovered ? accent_u32 : ink, text.c_str());

      if (active) {
        gui::set_mouse_cursor(gui::mouse_cursor_resize_ns);
      }
      if (hovered || active) {
        gui::set_tooltip(column.tip + ": " + std::to_string((int)std::lround(column.value * 100.f)) + "%");
      }
      else if (label_hovered) {
        gui::set_tooltip(column.value <= 0.f ? fan::trf("Unmute {}", column.tip) : fan::trf("Mute {}", column.tip));
      }
      any_hovered = any_hovered || hovered || label_hovered;
      any_active = any_active || active;

      // back into the settings
      switch (column.kind) {
      case 0: stream_settings.audio_volume = column.value; break;
      case 1: stream_settings.voice_volume = column.value; break;
      case 2: stream_settings.notify_volume = column.value; break;
      default:
        if (column.value != user_volume(column.label)) {
          voice_user_volumes[column.label] = column.value;
          voice_chat.set_user_volume(column.session, column.value);
        }
        break;
      }
    }
    // a drag let go
    released = released || (stream_volume_dragging && !any_active);
    if (released) {
      save_audio_settings();
      save_voice_settings();
    }

    auto now = std::chrono::steady_clock::now();
    // the speaker it opened from, and the gap up to the mixer, count as staying: while the mixer is open ImGui reports
    // the speaker as not hovered (the popup blocks it), so with the mouse resting on it the mixer closed after 300 ms,
    // the speaker was hovered again and opened it, over and over: the flicker
    fan::vec2 mouse = gui::get_io().MousePos;
    fan::vec2 popup_at = gui::get_window_pos();
    bool over_speaker = mouse.x >= std::min(icon_at.x, popup_at.x) - 4.f && mouse.x <= std::max(icon_at.x + icon_size, popup_at.x + width) + 4.f &&
      mouse.y >= popup_at.y + height - 2.f && mouse.y <= icon_at.y + icon_size + 4.f &&
      mouse.x >= icon_at.x - 4.f && mouse.x <= icon_at.x + icon_size + 4.f;
    bool staying = any_hovered || any_active || over_speaker || gui::is_window_hovered();
    if (staying) {
      stream_volume_popup_until = std::max(stream_volume_popup_until, now + std::chrono::milliseconds(300));
    }
    stream_volume_dragging = any_active;
    if (!staying && now > stream_volume_popup_until) {
      gui::close_current_popup();
    }
    gui::end_popup();
  }

void render_thread_t::ecps_gui_t::render_stream_empty_hint(fan::vec2 area) {
    std::string title;
    std::string detail;
    // the next step as a button under the text: 2 show the channels, 3 connect, 4 share
    int action = 0;
    bool others_sharing = false;
    for (const auto& channel : ecps_backend.channel_info) {
      for (std::uint32_t session : ecps_backend.streamers_of(channel.channel_id)) {
        others_sharing |= session != (std::uint32_t)ecps_backend.session_id.i;
      }
    }
    if (others_sharing) {
      title = fan::tr("Loading the stream...");
      detail = fan::tr("The first picture takes a moment");
    }
    else if (ecps_backend.is_streaming_to_any_channel()) {
      title = fan::tr("You are sharing");
      // the own preview in the corner shows it already
      if (network_frame_helper.own_max.x <= network_frame_helper.own_min.x) {
        detail = fan::tr("Turn on Preview in the settings to see it here");
      }
    }
    else if (!ecps_backend.channel_info.empty()) {
      title = fan::tr("Nobody is sharing yet");
      detail = ecps_backend.came_by_link() ? fan::tr("The stream starts here by itself once they share") :
        fan::tr("Share your screen, or wait for someone else");
      action = 4;
    }
    else if (!ecps_backend.connected) {
      title = fan::tr("Not connected");
      detail = fan::tr("Connect to a server to see its channels");
      action = 3;
    }
    else if (ecps_backend.link_inactive) {
      title = fan::tr("This link is not on");
      detail = fan::tr("It was ended, or not used for a month. Ask for a new one");
    }
    else if (auto notice = ecps_backend.channel_notice.load(); notice != ecps_backend_t::channel_notice_e::none) {
      bool removed = notice == ecps_backend_t::channel_notice_e::removed;
      title = removed ? fan::tr("The host removed you") : fan::tr("No more channels");
      detail = removed ? fan::tr("You can come back to that channel in ten minutes") :
        fan::tr("You have as many as this server allows. Delete one first");
      action = panel_shown(side_channels) ? 0 : 2;
    }
    else {
      title = fan::tr("Not in a channel");
      detail = fan::tr("Join or create one in the channels panel");
      action = panel_shown(side_channels) ? 0 : 2;
    }
    // a big screen in a soft patch over the words
    f32_t sign = gui::get_font_size() * 4.6f;
    // the words end in the middle of the view, higher when what is under them would reach the bar at the bottom
    f32_t line = gui::get_text_line_height_with_spacing();
    f32_t bar = area.y - gui::get_frame_height() * 1.9f - 12.f;
    f32_t under = gui::wrap_to_window(detail).size() * line + (action ? gui::get_frame_height() + 12.f : 0.f);
    f32_t middle = std::min(area.y * 0.5f, bar - under);
    f32_t top;
    {
      gui::text_scale_t big(1.3f, gui::font::bold);
      top = std::max(4.f, middle - gui::wrap_to_window(title).size() * gui::get_text_line_height_with_spacing());
      // straight on the background's picture the words were lost in its bright parts
      if (!background_image.empty()) {
        f32_t widest = 0.f;
        for (const auto& words : gui::wrap_to_window(title)) {
          widest = std::max(widest, gui::calc_text_size(words).x);
        }
        for (const auto& words : gui::wrap_to_window(detail)) {
          widest = std::max(widest, gui::calc_text_size(words).x / 1.3f);
        }
        f32_t from = std::max(top - sign, 0.f), to = middle + under;
        gui::draw_soft_shade(gui::get_window_draw_list(), gui::get_window_pos() + fan::vec2(area.x * 0.5f, (from + to) * 0.5f),
          fan::vec2(widest * 0.5f + sign * 1.6f, (to - from) * 0.5f + sign * 0.9f), 0.8f);
      }
      gui::set_cursor_pos_y(top);
      gui::text_centered_wrapped(title);
    }
    f32_t sign_y = top - gui::get_font_size() * 0.5f - sign * 0.5f;
    if (sign_y - sign * 0.5f > 4.f) {
      gui::draw_icon_patch(gui::get_window_draw_list(), action == 3 ? icon_e::server : icon_e::monitor,
        gui::get_window_pos() + fan::vec2(area.x * 0.5f, sign_y), sign, gui::widget_palette.accent_text);
    }
    gui::push_style_color(gui::col_text, fan::color(0.68f, 0.68f, 0.68f, 1.f));
    gui::text_centered_wrapped(detail);
    gui::pop_style_color();
    if (action == 0) {
      return;
    }
    gui::dummy(fan::vec2(0, 6.f));
    if (action == 4) {
      bool compact = gui::pill_button_width(stream_button_renderer_t::share_button_text(false)) > area.x - 16.f;
      f32_t share_width = gui::pill_button_width(stream_button_renderer_t::share_button_text(compact));
      if (share_width > area.x - 8.f || gui::get_cursor_pos_y() + gui::get_frame_height() > bar) {
        return; // the bar has it
      }
      gui::set_cursor_pos_x((area.x - share_width) / 2);
      gui::push_id("empty_view"); // the bar at the bottom has the same button in this window
      stream_button_renderer_t::render_stream_toggle_button(selected_channel_id, fan::vec2(share_width, 0), compact);
      gui::pop_id();
      return;
    }
    if (action != 2 && updater_t::from_server) {
      return; // a page has the one server it came from, it goes on trying by itself
    }
    const char* label = action == 2 ? fan::tr("Show the channels") : fan::tr("Connect to a server");
    f32_t width = gui::calc_text_size(label).x + gui::get_style().FramePadding.x * 2.f;
    gui::set_cursor_pos_x((area.x - width) / 2);
    if (gui::primary_button(label)) {
      if (action == 2) {
        open_side_panel(side_channels);
      }
      else {
        drop_down_server.toggle_render_server_connect = true;
      }
    }
  }

void render_thread_t::ecps_gui_t::update_debug_sample() {
    auto now = std::chrono::steady_clock::now();
    f32_t seconds = std::chrono::duration<f32_t>(now - debug_sample.at).count();
    if (seconds >= 1.f) {
      std::uint64_t view_packets = ecps_backend.view_udp_packets.load();
      std::uint64_t view_bytes = ecps_backend.view_udp_bytes.load();
      std::uint64_t share_packets = ecps_backend.stream_udp_packets.load();
      std::uint64_t share_bytes = ecps_backend.stream_udp_bytes.load();
      std::uint64_t decoded = ecps_backend.view_frames_decoded.load();
      std::uint64_t assembled = ecps_backend.view_frames_assembled.load();
      std::uint64_t shared = ecps_backend.share_frames_encoded.load();
      if (debug_sample.at != std::chrono::steady_clock::time_point{}) {
        debug_sample.view_pps = (view_packets - debug_sample.view_packets) / seconds;
        debug_sample.view_kbps = (view_bytes - debug_sample.view_bytes) * 8.f / 1000.f / seconds;
        debug_sample.share_pps = (share_packets - debug_sample.share_packets) / seconds;
        debug_sample.share_kbps = (share_bytes - debug_sample.share_bytes) * 8.f / 1000.f / seconds;
        debug_sample.decoded_fps = (decoded - debug_sample.decoded) / seconds;
        debug_sample.assembled_fps = (assembled - debug_sample.assembled) / seconds;
        debug_sample.share_fps = (shared - debug_sample.share_frames) / seconds;
        debug_sample.view_kbps_history.push(debug_sample.view_kbps);
        debug_sample.decoded_fps_history.push(debug_sample.decoded_fps);
        debug_sample.share_kbps_history.push(debug_sample.share_kbps);
        debug_sample.share_fps_history.push(debug_sample.share_fps);
        debug_sample.ping_history.push(ecps_backend.ping_ms);
        {
          fan::graphics::vram_usage_t vram;
          bool known = fan::graphics::get_vram_usage(vram);
          debug_sample.vram_mb_history.push(known ? (f32_t)(vram.used / 1048576.0) : 0.f);
          debug_sample.card_vram_mb_history.push(known ? (f32_t)(vram.card_used / 1048576.0) : 0.f);
        }
        perf_log_tick();
      }
      debug_sample.view_packets = view_packets;
      debug_sample.view_bytes = view_bytes;
      debug_sample.share_packets = share_packets;
      debug_sample.share_bytes = share_bytes;
      debug_sample.decoded = decoded;
      debug_sample.assembled = assembled;
      debug_sample.share_frames = shared;
      debug_sample.voices = midi_host.synth.active_voices();
      debug_sample.at = now;
    }
  }

void render_thread_t::ecps_gui_t::perf_collect_send(bool sharing) {
    auto take = [](std::atomic<std::uint64_t>& value) { return value.exchange(0, std::memory_order_relaxed); };
    std::uint64_t flushed = take(send_debug.flushed), backlog_idrs = take(send_debug.backlog_idrs),
      lock_misses = take(send_debug.lock_misses), max_queue = take(send_debug.max_queue), max_gap_us = take(send_debug.max_gap_us),
      queued = take(send_debug.queued), sent = take(send_debug.sent), cap_stops = take(send_debug.cap_stops),
      bucket_stops = take(send_debug.bucket_stops);
    perf_log.queued += queued;
    perf_log.sent += sent;
    perf_log.flushed += flushed;
    perf_log.backlog_idrs += backlog_idrs;
    perf_log.lock_misses += lock_misses;
    perf_log.passes += take(send_debug.passes);
    perf_log.chunks += take(send_debug.chunks);
    perf_log.cap_stops += cap_stops;
    perf_log.bucket_stops += bucket_stops;
    perf_log.send_us += take(send_debug.send_us);
    perf_log.max_send_us = std::max(perf_log.max_send_us, take(send_debug.max_send_us));
    perf_log.max_gap_us = std::max(perf_log.max_gap_us, max_gap_us);
    perf_log.max_queue = std::max(perf_log.max_queue, max_queue);
    if (!sharing) {
      return;
    }
    if (flushed || lock_misses) {
      perf_warn("send_drop", "threw away " + std::to_string(flushed) + " waiting frames for a keyframe (" +
        std::to_string(backlog_idrs) + " asked for by a long queue, up to " + std::to_string(max_queue) + " waited), " +
        std::to_string(lock_misses) + " lost to a locked queue, in the last second: " + std::to_string(queued) + " queued, " +
        std::to_string(sent) + " sent, " + std::to_string(cap_stops) + " passes hit the packet limit, " +
        std::to_string(bucket_stops) + " the bitrate budget, longest wait between passes " + fan::number_text(max_gap_us / 1000.0, 1) + " ms");
    }
  }

void render_thread_t::ecps_gui_t::perf_warn(const std::string& kind, const std::string& text) {
    auto now = std::chrono::steady_clock::now();
    auto it = perf_log.warned_at.find(kind);
    if (it != perf_log.warned_at.end() && now - it->second < std::chrono::seconds(60)) {
      return;
    }
    perf_log.warned_at[kind] = now;
    fan::print("perf: " + text);
  }

void render_thread_t::ecps_gui_t::perf_log_tick() {
    auto* rt = get_render_thread();
    if (!rt) {
      return;
    }
    auto now = std::chrono::steady_clock::now();
    bool sharing = ecps_backend.is_streaming_to_any_channel();
    bool watching = debug_sample.view_pps > 0.5f;

    // what was lost in the last second
    auto& stats = ecps_backend.view.m_stats;
    std::uint64_t packet_drops_now = stats.Packet_HeadDrop + stats.Packet_BodyDrop;
    std::uint64_t frames = stats.Frame_Total - perf_log.frame_total;
    std::uint64_t frames_lost = stats.Frame_Drop - perf_log.frame_drop;
    std::uint64_t packets = stats.Packet_Total - perf_log.packet_total;
    std::uint64_t packets_lost = packet_drops_now - perf_log.packet_drop;
    // of the lost frames, the ones this computer dropped (decode queue full, decode failed) rather than the network
    auto delta = [](std::uint64_t now_value, std::uint64_t& last) { std::uint64_t d = now_value - last; last = now_value; return d; };
    std::uint64_t keyframe_waits = delta(ecps_backend.view_keyframe_waits.load(), perf_log.keyframe_waits);
    std::uint64_t queue_full = delta(ecps_backend.view_queue_full.load(), perf_log.queue_full);
    std::uint64_t decode_failed = delta(ecps_backend.view_decode_failed.load(), perf_log.decode_failed);
    perf_log.frame_total = stats.Frame_Total;
    perf_log.frame_drop = stats.Frame_Drop;
    perf_log.packet_total = stats.Packet_Total;
    perf_log.packet_drop = packet_drops_now;
    // frames dropped here can have come in before this second: more of them than came in it is all, not 444%
    f32_t frame_loss = frames ? frames_lost * 100.f / std::max(frames, frames_lost) : 0.f;
    f32_t packet_loss = packets + packets_lost ? packets_lost * 100.f / (packets + packets_lost) : 0.f;
    // lost on the way (not dropped here): the sharer is told, it lowers its bitrate until the losses stop. A
    // congested upload loses packets, the keyframes that would repair it most of all, and the picture froze
    if (watching && packet_loss >= 1.f) {
      if (auto* rt = render_thread_ptr.load(std::memory_order_acquire)) {
        rt->ecps_gui.report_viewer_loss((std::uint8_t)std::clamp((int)std::lround(packet_loss), 1, 100));
      }
    }
    {
      f32_t ping = (f32_t)ecps_backend.ping_ms;
      perf_log.quality_frame_loss = frame_loss;
      perf_log.quality_packet_loss = packet_loss;
      perf_log.quality = !watching ? -1 : frame_loss > 10.f || packet_loss > 5.f || ping > 250.f ? 2
        : frame_loss > 2.f || packet_loss > 1.f || ping > 120.f ? 1 : 0;
    }

    std::string encoder_name = rt->screen_encoder.encoder_.get_codec_name();
    auto& decoder = rt->screen_decoder.decoder_;
    std::string decoder_name = (decoder.using_hardware_ ? decoder.get_hardware_type_string() : std::string("CPU")) +
      (rt->screen_decoder.zero_copy_active() ? ", zero copy" : "");
    std::size_t queued = ecps_backend.share.m_NetworkFlow.FrameList.Usage();

    perf_collect_send(sharing);

    {
      auto& encoder = rt->screen_encoder;
      std::uint64_t frames_now = encoder.new_frames, wait_now = encoder.screen_wait_ns;
      std::uint64_t got = frames_now - perf_log.seen_new_frames, waited = wait_now - perf_log.seen_wait_ns;
      perf_log.seen_new_frames = frames_now;
      perf_log.seen_wait_ns = wait_now;
      perf_log.screen_fps = (f32_t)got;
      perf_log.screen_ms = got ? waited / 1e6f / got : 0.f;
      perf_log.sum_new_frames += got;
      perf_log.sum_wait_ns += waited;
    }

    if (sharing) {
      int target = std::max(1, (int)rt->screen_encoder.config_.frame_rate);
      f32_t budget = 1000.f / target;
      f32_t capture_ms = stage_times.capture.ms.load();
      f32_t encode_ms = stage_times.encode.ms.load();
      perf_log.share_slow_seconds = debug_sample.share_fps < target * 0.8f ? perf_log.share_slow_seconds + 1 : 0;
      if (perf_log.share_slow_seconds == 5) {
        std::string why;
        // one frame is captured, then encoded, before the next is asked for: the two together are what has to fit
        // (capture 7 + encode 15 ms came out as 42 fps, though neither alone was over the 16.7 ms)
      #if !defined(_WIN32)
        // the desktop sends a frame only when something on it changed: a still screen gives few, and the capture's
        // time (it includes the wait) grows with it. That is not a slow desktop
        bool still_screen = perf_log.screen_fps < target * 0.5f;
      #else
        bool still_screen = false;
      #endif
        if (still_screen) {
          why = "the screen gave only " + fan::number_text(perf_log.screen_fps, 0) +
            " new frames: the desktop sends one only when something on it changes, a still screen sends few";
        }
        else if (capture_ms + encode_ms > budget * 0.9f && capture_ms > 2.f && encode_ms > 2.f) {
          bool cpu_frames = encoder_name.find("nvenc") != std::string::npos && !rt->screen_encoder.encoder_.uses_gpu_frames();
          why = "capturing (" + fan::number_text(capture_ms, 1) + " ms) and encoding (" + fan::number_text(encode_ms, 1) +
            " ms) take " + fan::number_text(capture_ms + encode_ms, 1) + " ms together, more than the " + fan::number_text(budget, 1) +
            " ms a frame has" + (cpu_frames ?
#if defined(_WIN32)
            ": the frames go through the CPU, GPU input could not start (see the gpu input line)" :
#else
            // Linux: the capture time includes waiting for the desktop's next frame, a slow desktop shows here
            ": the desktop gives its frames slowly (the capture line says if they come through memory or the GPU)" :
#endif
            ": the GPU is busy (a game)");
        }
        else if (encode_ms > budget * 0.8f) {
          why = "encoding takes " + fan::number_text(encode_ms, 1) + " ms of the " + fan::number_text(budget, 1) + " ms a frame has (" +
            encoder_name + (encoder_name.rfind("lib", 0) == 0 ? ", the CPU encoder: try Encode on GPU" : "") + ")";
        }
        else if (capture_ms > budget * 0.8f) {
          // the capture's time includes waiting for the screen to have a new picture: on Linux the compositor sends
          // one only when something changed, a still screen read as "capturing takes 384 ms"
          why = "getting a frame takes " + fan::number_text(capture_ms, 1) + " ms of the " + fan::number_text(budget, 1) +
            " ms a frame has, waiting for a new picture included (" + fan::number_text(perf_log.screen_fps, 0) +
            " new ones came: a still screen sends few, a busy compositor or GPU sends them late)";
        }
        else if (queued > 2) {
          why = std::to_string(queued) + " frames wait to be sent: the bitrate is too high for the upload";
        }
        else if (perf_log.screen_ms > budget * 0.8f) {
          why = "the screen gave " + fan::number_text(perf_log.screen_fps, 0) + " new frames, getting each took " +
            fan::number_text(perf_log.screen_ms, 1) + " ms (waiting for the screen included): the screen or the compositor gives no more";
        }
        else {
          why = "the screen gave " + fan::number_text(perf_log.screen_fps, 0) + " new frames in the last second, each in " +
            fan::number_text(perf_log.screen_ms, 1) + " ms, encoding " + fan::number_text(encode_ms, 1) +
            " ms: a still screen, or a game capped below " + std::to_string(target) + " fps";
        }
        perf_warn("share_fps", "sending " + fan::number_text(debug_sample.share_fps, 0) + " of " + std::to_string(target) + " fps: " + why);
      }
    }
    else {
      perf_log.share_slow_seconds = 0;
      perf_log.sum_new_frames = perf_log.sum_wait_ns = 0; // the preview captures too, its frames are not the share's
    }

    if (watching) {
      bool behind = debug_sample.assembled_fps > debug_sample.decoded_fps + 3.f;
      perf_log.decode_behind_seconds = behind ? perf_log.decode_behind_seconds + 1 : 0;
      // decoding itself fast but frames still fall behind: the decode thread waits on something else (the window
      // drawing slowly, the GPU busy), "decodes too slowly" with 0.7 ms a frame read as nonsense
      f32_t decode_ms = stage_times.decode.ms.load();
      f32_t frame_ms = debug_sample.assembled_fps > 0.f ? 1000.f / debug_sample.assembled_fps : 0.f;
      if (perf_log.decode_behind_seconds == 5 && decode_ms < frame_ms * 0.5f) {
        perf_warn("decode", "frames fall behind though decoding takes only " + fan::number_text(decode_ms, 1) + " ms: " +
          fan::number_text(debug_sample.assembled_fps, 0) + " frames/s come in, " + fan::number_text(debug_sample.decoded_fps, 0) +
          " decoded. The decoder waits on this computer (the window drew " + fan::number_text(draw_rate.fps.load(std::memory_order_relaxed), 0) +
          " times a second, slowest " + fan::number_text(draw_rate.slowest_ms.load(std::memory_order_relaxed), 0) + " ms; a busy GPU or CPU)");
      }
      else if (perf_log.decode_behind_seconds == 5) {
        perf_warn("decode", "this computer decodes too slowly: " + fan::number_text(debug_sample.assembled_fps, 0) + " frames/s come in, " +
          fan::number_text(debug_sample.decoded_fps, 0) + " decoded, decode takes " + fan::number_text(stage_times.decode.ms.load(), 1) +
          " ms (" + decoder_name + (decoder.using_hardware_ ? "" : ": try Decode on GPU") + ")");
      }
      // decoded in time but drawn less often: the window, not the stream
      f32_t draw_fps = draw_rate.fps.load(std::memory_order_relaxed);
      bool draw_behind = draw_fps < debug_sample.decoded_fps * 0.8f && debug_sample.decoded_fps > 10.f;
      perf_log.draw_behind_seconds = draw_behind ? perf_log.draw_behind_seconds + 1 : 0;
      if (perf_log.draw_behind_seconds == 5) {
        perf_warn("draw", "this window draws only " + fan::number_text(draw_fps, 0) + " times a second (slowest frame " +
          fan::number_text(draw_rate.slowest_ms.load(std::memory_order_relaxed), 0) + " ms) while " +
          fan::number_text(debug_sample.decoded_fps, 0) + " frames/s are decoded: the stream shows at the window's rate. Near the monitor's refresh rate that is the most it can show");
      }
      if (frames >= 5 && frame_loss > 5.f) {
        std::uint64_t here = std::min(frames_lost, queue_full + decode_failed);
        std::string why;
        if (here * 2 >= frames_lost) {
          why = "dropped on this computer: " + std::to_string(queue_full) + " found the decode queue full, " +
            std::to_string(decode_failed) + " failed to decode";
        }
        else if (packets_lost == 0) {
          why = "no packet went missing, the frames came too late (the sharer's upload or the server is slow)";
        }
        else {
          why = "data is lost between the sharer, the server and here";
          ecps_backend.share_congestion.watched_loss.store(fan::event::now(), std::memory_order_relaxed);
        }
        perf_warn("frame_loss", "lost " + fan::number_text(frame_loss, 0) + "% of frames in the last second (" + std::to_string(frames_lost) +
          " lost, " + std::to_string(frames) + " came in), " + fan::number_text(packet_loss, 1) + "% of packets, ping " +
          fan::number_text(ecps_backend.ping_ms, 0) + " ms: " + why);
      }
      // held back while waiting for a keyframe: normal for a moment after watching starts or a frame is lost
      if (keyframe_waits >= 30) {
        // after frames lost here, the wait is for the keyframe asked for because of them, the sharer isn't slow
        perf_warn("keyframe_wait", "waited for a keyframe for " + std::to_string(keyframe_waits) + " frames in the last second" +
          (queue_full + decode_failed > 0 ? ": frames were dropped on this computer, the picture holds until the sharer's next keyframe"
            : ": the sharer is slow to send one (an older version, or its upload is full)"));
      }
    }
    else {
      perf_log.decode_behind_seconds = 0;
    }

    if ((sharing || watching) && ecps_backend.ping_ms > 150.f) {
      perf_warn("ping", "ping to the server is " + fan::number_text(ecps_backend.ping_ms, 0) + " ms");
    }

    // the sums cover the time since the last summary, which is 30 s only when this ran every second: divided by
    // that time, not by 30 (a window that drew rarely, or a pause in sharing, made 60 fps read as 91)
    auto reset_sums = [&] {
      perf_log.queued = perf_log.sent = perf_log.flushed = perf_log.backlog_idrs = perf_log.lock_misses = perf_log.passes = 0;
      perf_log.chunks = perf_log.cap_stops = perf_log.bucket_stops = perf_log.send_us = 0;
      perf_log.max_send_us = perf_log.max_gap_us = perf_log.max_queue = 0;
      perf_log.sum_new_frames = perf_log.sum_wait_ns = 0;
    };
    if (!sharing && !watching) {
      // nothing to report: the next summary starts from here, not with what piled up meanwhile
      perf_log.summary_at = now;
      reset_sums();
    }
    if ((sharing || watching) && now - perf_log.summary_at >= std::chrono::seconds(30)) {
      f64_t seconds = std::max(1.0, std::chrono::duration<f64_t>(now - perf_log.summary_at).count());
      perf_log.summary_at = now;
      if (sharing) {
        fan::print("perf: sending " + fan::size_text(rt->screen_encoder.config_.width, rt->screen_encoder.config_.height) + " " +
          // the 30 s average like the rest of the line, not the last second's sample (a short still moment read as 26/60)
          fan::number_text(perf_log.sent / seconds, 0) + "/" + std::to_string((int)rt->screen_encoder.config_.frame_rate) + " fps " +
          fan::bitrate_text(debug_sample.share_kbps) + ", capture " + fan::number_text(stage_times.capture.ms.load(), 1) +
          " ms, encode " + fan::number_text(stage_times.encode.ms.load(), 1) + " ms (" + encoder_name + "), compression " +
          fan::number_text(ecps_backend.share_compression.load(std::memory_order_relaxed), 0) + " (over 30 loses detail), " +
          std::to_string(queued) + " frames queued, the screen gave " + fan::number_text(perf_log.sum_new_frames / seconds, 1) +
          " new frames/s, " + fan::number_text(perf_log.sum_new_frames ? perf_log.sum_wait_ns / 1e6 / perf_log.sum_new_frames : 0.0, 1) +
          " ms each (waiting for the screen included)");
        // where the frames went: sent whole, thrown away for a keyframe, or lost before the queue. And how the network
        // loop kept up: packets per pass, passes stopped by the packet limit or the bitrate budget, the longest stall
        auto& p = perf_log;
        fan::print("perf: send path " + fan::number_text(p.queued / seconds, 1) + " frames/s queued, " + fan::number_text(p.sent / seconds, 1) +
          " sent, " + std::to_string(p.flushed) + " thrown away (" + std::to_string(p.backlog_idrs) + " keyframes for a long queue), " +
          std::to_string(p.lock_misses) + " lost to a locked queue, most waiting " + std::to_string(p.max_queue) + ". " +
          fan::number_text(p.passes / seconds, 0) + " passes/s, " + fan::number_text(p.passes ? (f64_t)p.chunks / p.passes : 0.0, 1) +
          " packets each, " + fan::number_text(p.passes ? p.send_us / 1000.0 / p.passes : 0.0, 2) + " ms each (longest " +
          fan::number_text(p.max_send_us / 1000.0, 1) + " ms), " + std::to_string(p.cap_stops) + " stopped at the packet limit, " +
          std::to_string(p.bucket_stops) + " at the bitrate budget, longest stall " + fan::number_text(p.max_gap_us / 1000.0, 1) + " ms");
      #if !defined(_WIN32)
        // which screen frames were picked: thrown away ones are gaps of two frames in the stream and the own preview
        {
          auto& e = rt->screen_encoder;
          static std::uint64_t seen_thrown = 0, seen_late = 0;
          std::uint64_t thrown = e.picker_thrown.load(std::memory_order_relaxed), late = e.picker_late.load(std::memory_order_relaxed);
          std::uint64_t refresh = e.capture_thread_.refresh_interval_ns();
          fan::print("perf: frame picker " + (refresh ? "screen " + fan::number_text(1e9 / refresh, 0) + " Hz" : std::string("screen rate not known yet")) +
            ", a frame each " + fan::number_text(e.picker_step_ns.load(std::memory_order_relaxed) / 1e6, 1) + " ms +-" +
            fan::number_text(e.picker_tolerance_ns.load(std::memory_order_relaxed) / 1e6, 1) + ", " + std::to_string(thrown - seen_thrown) +
            " frames thrown away (a newer came before it was due), " + std::to_string(late - seen_late) + " taken late");
          seen_thrown = thrown;
          seen_late = late;
        }
      #endif
        // uneven out of the encoder: the screen gives frames in bunches. Even there but not when sent: the send pacing
        fan::print("perf: frame spacing out of the encoder " + pacing_encoded.take() + ", sent " + pacing_sent.take());
      }
      reset_sums();
      {
        fan::graphics::vram_usage_t vram;
        if (fan::graphics::get_vram_usage(vram)) {
          fan::print("perf: GPU memory " + fan::number_text(vram.used / 1048576.0, 0) + " MB used by ECPS, the card has " +
            fan::number_text(vram.total / 1048576.0, 0) + " MB, ECPS may use " + fan::number_text(vram.budget / 1048576.0, 0) + " MB");
        }
      }
      if (watching) {
        // "fps" is what arrives whole. Lower than the sharer sends: lost on the way. Decoded lower than that: this computer
        fan::print("perf: receiving " + fan::size_text(rt->screen_decoder.decoded_size.x, rt->screen_decoder.decoded_size.y) + " " +
          fan::number_text(debug_sample.assembled_fps, 0) + " fps " + fan::bitrate_text(debug_sample.view_kbps) +
          ", decoded " + fan::number_text(debug_sample.decoded_fps, 0) + "/s, decode " + fan::number_text(stage_times.decode.ms.load(), 1) +
          " ms (" + decoder_name + "), upload " + fan::number_text(stage_times.upload.ms.load(), 1) + " ms, lost " +
          fan::number_text(frame_loss, 1) + "% frames " + fan::number_text(packet_loss, 1) + "% packets, ping " +
          fan::number_text(ecps_backend.ping_ms, 0) + " ms, shown " + fan::number_text(rt->displayed_fps, 0) + "/s, window draws " +
          fan::number_text(draw_rate.fps.load(std::memory_order_relaxed), 0) + "/s (slowest " +
          fan::number_text(draw_rate.slowest_ms.load(std::memory_order_relaxed), 0) + " ms)");
        {
          std::string line;
          for (const auto& [name, value] : rt->screen_decoder.debug_values()) {
            line += (line.empty() ? "" : "; ") + name + " " + value;
          }
          for (const auto& [name, value] : fan::network::connection_debug()) {
            line += (line.empty() ? "" : "; ") + name + " " + value;
          }
          if (!line.empty()) {
            fan::print("perf: " + line);
          }
        }
        // uneven on arrival but even at the sharer: the network. Even on arrival, uneven shown: this computer
        float playout_ms = ecps_backend.view_playout_ms.load(std::memory_order_relaxed);
        static std::uint64_t seen_timed = 0;
        std::uint64_t timed = ecps_backend.view_timed_frames.load(std::memory_order_relaxed);
        bool stamped = timed != seen_timed;
        seen_timed = timed;
        // where the sharer's frame times went: on frames shown, in repair packets, or late (after the frame was shown)
        auto& st = ecps_backend.view.stamp_stats;
        static std::uint64_t seen[7] = {};
        std::uint64_t now_counts[7] = {st.frames.load(), st.timed.load(), st.unstamped.load(), st.stamped_repairs.load(),
          st.repairs.load(), st.late_repairs.load(), st.late_repair_ns.load()};
        std::uint64_t d[7];
        for (int i = 0; i < 7; ++i) {
          d[i] = now_counts[i] - seen[i];
          seen[i] = now_counts[i];
        }
        fan::print("perf: frame spacing arrived " + pacing_arrived.take() + ", shown " + pacing_shown.take() +
          (stamped ? ", held " + fan::number_text(playout_ms, 1) + " ms to even out the network" +
            (display_phase.locked_hz.load() > 0.f ? ", in step with the screen's " + fan::number_text(display_phase.locked_hz.load(), 0) +
              " Hz (" + (display_phase.by_draws.load() ? "the window's draws, " : "the compositor's timing, ") +
              fan::number_text(display_phase.offset_ns.load() / 1e6, 1) + " ms later)" :
              ", not in step with the screen (its refresh and the stream don't divide evenly)") :
          ", not evened out") + ". Timed " + std::to_string(d[1]) + " of " + std::to_string(d[0]) + " frames, " +
          std::to_string(d[2]) + " shown without their time (it came over 4 ms after the frame), repair packets " +
          std::to_string(d[4]) + " (" + std::to_string(d[3]) + " with the time), " + std::to_string(d[5]) +
          " after the frame was shown" + (d[5] ? " by " + fan::number_text(d[6] / 1e6 / d[5], 1) + " ms" : std::string()));
      }
    }
  }

void render_thread_t::ecps_gui_t::render_debug_tab() {
    // the stream view draws the picture, any other tab has to hide it
    if (auto* rt = get_render_thread(); rt) {
      rt->network_frame.set_size(0);
    }
    owner->engine.viewport_set(owner->engine.orthographic_render_view.viewport, 0, owner->engine.window.get_size());
    render_debug_content(false);
}

void render_thread_t::ecps_gui_t::render_debug_content(bool in_panel) {


    auto number = [](double value, int decimals) { return fan::number_text(value, decimals); };
    // megabytes as "812 MB", from 1024 on as "11.0 GB"
    auto memory_text = [](double mb) {
      return mb >= 1024.0 ? fan::number_text(mb / 1024.0, 1) + " GB" : fan::number_text(mb, 0) + " MB";
    };
    // the name at the left, the value at the right edge; a long value goes on the next line
    std::string all; // every row as text, for the copy button
    auto row = [&all](const char* label, const std::string& value) {
      all += std::string(label) + ": " + value + "\n";
      f32_t start = gui::get_cursor_pos_x();
      f32_t room = gui::get_content_region_avail().x;
      f32_t value_width = gui::calc_text_size(value).x;
      gui::text_disabled(label);
      if (gui::calc_text_size(label).x + 16.f + value_width <= room) {
        gui::same_line();
        gui::set_cursor_pos_x(start + room - value_width);
        gui::text(value);
      }
      else {
        gui::text_wrapped(value);
      }
    };
    // a size that was never set holds garbage, show that as "none yet" instead of a huge number
    auto size_text = [](auto x, auto y) {
      long long width = (long long)x;
      long long height = (long long)y;
      if (width <= 0 || height <= 0 || width > 16384 || height > 16384) {
        return std::string(fan::tr("none yet"));
      }
      return std::to_string(width) + " x " + std::to_string(height);
    };

    // the last 90 seconds as a line scaled to its own highest value, nothing is drawn for a value that stayed 0
    // second: a dimmer line under the main one, on the same scale (ECPS's part of the whole card's memory)
    auto graph = [&](const char* label, const debug_sample_t::history_t& history, const char* unit,
      const debug_sample_t::history_t* second = nullptr, const char* second_label = nullptr) {
      f32_t peak = *std::max_element(history.values.begin(), history.values.end());
      if (second) {
        peak = std::max(peak, *std::max_element(second->values.begin(), second->values.end()));
      }
      if (peak <= 0.f) {
        return;
      }
      gui::dummy(fan::vec2(0.f, 2.f)); // apart from the row or graph above
      std::size_t count = history.values.size();
      // memory graphs (unit MB) say each value with its own unit, GB from 1024 MB on
      bool memory = std::strcmp(unit, "MB") == 0;
      auto value_text = [&](f32_t value) { return memory ? memory_text(value) : number(value, 0); };
      f32_t now_value = history.values[(history.head + count - 1) % count];
      std::string text = memory ? fan::trf("{}  now {}, peak {}", fan::tr(label), value_text(now_value), value_text(peak)) :
        fan::trf("{}  now {}, peak {} {}", fan::tr(label), value_text(now_value), value_text(peak), unit);
      if (second && second_label) {
        f32_t second_value = second->values[(second->head + count - 1) % count];
        text += memory ? fan::trf(",  {} {}", fan::tr(second_label), value_text(second_value)) :
          fan::trf(",  {} {} {}", fan::tr(second_label), value_text(second_value), unit);
      }
      // the words over the lines, not under them. In a narrow panel on more than one line, the peak was cut off
      f32_t head = gui::get_font_size() * 1.3f;
      f32_t graph_width = std::max(gui::get_content_region_avail().x, 120.f);
      std::vector<std::string> words;
      {
        gui::text_scale_t small(0.85f);
        words = gui::wrap_to_width(text, graph_width - 16.f);
        head += gui::get_font_size() * (std::max<std::size_t>(words.size(), 1) - 1);
      }
      fan::vec2 size(graph_width, gui::get_frame_height() * 1.8f + head);
      std::uint32_t main_color = gui::widget_palette.accent_hover;
      std::uint32_t second_color = 0xff909090u;
      fan::vec2 min = gui::get_cursor_screen_pos();
      auto* list = gui::get_window_draw_list();
      list->add_rect_filled(min, min + size, gui::tone::field, 8.f);
      list->add_rect(min, min + size, gui::tone::line, 8.f, 0, 1.f);
      f32_t left = min.x + 8.f, width = size.x - 16.f;
      f32_t bottom = min.y + size.y - 6.f, tall = size.y - head - 8.f;
      auto point = [&](const debug_sample_t::history_t& h, std::size_t i) {
        return fan::vec2(left + width * i / (count - 1), bottom - tall * h.values[(h.head + i) % count] / (peak * 1.05f));
      };
      // from the first value on: the time before it (the program just started) is not a value of 0
      auto first_of = [&](const debug_sample_t::history_t& h) {
        std::size_t i = 0;
        while (i + 2 < count && h.values[(h.head + i) % count] <= 0.f) {
          ++i;
        }
        return i;
      };
      std::size_t first = first_of(history);
      if (second) {
        for (std::size_t i = first_of(*second); i < count; ++i) {
          list->path_line_to(point(*second, i));
        }
        list->path_stroke(second_color, 0, 1.5f);
      }
      // a faint fill under the line
      for (std::size_t i = first; i + 1 < count; ++i) {
        fan::vec2 a = point(history, i), b = point(history, i + 1);
        list->add_rect_filled(fan::vec2(a.x, (a.y + b.y) * 0.5f), fan::vec2(b.x, bottom), (main_color & 0x00ffffffu) | 0x18000000u);
      }
      for (std::size_t i = first; i < count; ++i) {
        list->path_line_to(point(history, i));
      }
      list->path_stroke(main_color, 0, 1.5f);
      {
        gui::text_scale_t small(0.85f);
        f32_t y = min.y + 5.f;
        for (const auto& line : words) {
          list->add_text(fan::vec2(min.x + 8.f, y), 0xffa0a0a0u, gui::fit_title(line, size.x - 16.f).c_str());
          y += gui::get_font_size();
        }
      }
      gui::dummy(size);
    };

    if (!gui::begin_child("##debug_panel", fan::vec2(0, 0), !in_panel)) {
      gui::end_child();
      return;
    }
    if (!in_panel) {
      glass_sheen(); // in a side panel it was a box in a box
    }
    auto* rt = get_render_thread();
    auto& io = gui::get_io();

    static std::string all_shown; // last frame's rows
    if (gui::button(fan::tr("Copy all numbers"))) {
      owner->engine.window.set_clipboard(all_shown);
      gui::notify(fan::tr("Copied"), gui::notice_e::done);
    }
    settings_section_icon(icon_e::chip, fan::tr("Program"));
    row(fan::tr("Version"), std::string(ecps_version) + (ecps_update_marker[0] ? std::string(" [") + ecps_update_marker + "]" : std::string()));
    row(fan::tr("Build"), updater.build_short().empty() ? std::string(fan::tr("unknown commit")) : updater.build_short());
    row(fan::tr("Server"), ecps_backend.ip + ":" + std::to_string(ecps_backend.port));
    row(fan::tr("Ping to server"), number(ecps_backend.ping_ms, 1) + " ms");
    row(fan::tr("Session id"), std::to_string((long long)ecps_backend.session_id.i));
    row(fan::tr("Window"), size_text(owner->engine.window.get_size().x, owner->engine.window.get_size().y));
    row(fan::tr("UI frame rate"), number(io.Framerate, 0) + " fps");
    // this program's share of the graphics card's memory (the driver's figure, Vulkan's memory budget)
    {
      fan::graphics::vram_usage_t vram;
      if (fan::graphics::get_vram_usage(vram)) {
        row(fan::tr("GPU memory"), fan::trf("{} of {} (may use {})", memory_text(vram.used / 1048576.0),
          memory_text(vram.total / 1048576.0), memory_text(vram.budget / 1048576.0)));
        if (vram.card_used) {
          row(fan::tr("Whole card"), fan::trf("{} of {} used by all programs", memory_text(vram.card_used / 1048576.0),
            memory_text(vram.total / 1048576.0)));
        }
        if (int percent = ecps_backend.share_gpu_memory_percent.load(std::memory_order_relaxed); percent < 100) {
          row(fan::tr("Stream size"), fan::trf("{}% (the graphics card's memory is almost full)", percent));
        }
      }
      else {
        row(fan::tr("GPU memory"), fan::tr("the driver does not tell"));
      }
    }
    graph("Ping", debug_sample.ping_history, "ms");
    // the whole card (accent) with ECPS's part (gray) when the driver tells the card's use, ECPS alone otherwise
    if (debug_sample.card_vram_mb_history.values[(debug_sample.card_vram_mb_history.head + debug_sample.card_vram_mb_history.values.size() - 1) %
      debug_sample.card_vram_mb_history.values.size()] > 0.f) {
      graph("GPU memory, whole card", debug_sample.card_vram_mb_history, "MB", &debug_sample.vram_mb_history, "ECPS");
    }
    else {
      graph("GPU memory", debug_sample.vram_mb_history, "MB");
    }

    if (rt) {
      settings_section_icon(icon_e::chip, fan::tr("Capture and encoder (this computer shares)"));
      // what is left from the last share, or never was, only looks like a fault
      bool capturing = ecps_backend.is_streaming_to_any_channel();
#if !defined(_WIN32)
      capturing |= capture_armed.load(); // kept open between shares
#endif
      if (!capturing) {
        gui::text_disabled(fan::tr("Not sharing now"));
      }
      else {
      auto& geometry = rt->screen_encoder.mdscr.Geometry;
      row(fan::tr("Screen captured at"), size_text(geometry.Resolution.x, geometry.Resolution.y) +
        (geometry.Resolution.x == 0 || geometry.Resolution.y == 0 ? "" :
          geometry.Resolution.y > geometry.Resolution.x ? fan::tr("  (portrait)") : fan::tr("  (landscape)")));
      row(fan::tr("Encoded as"), size_text(rt->screen_encoder.config_.width, rt->screen_encoder.config_.height) + " @ " +
        std::to_string((long long)rt->screen_encoder.config_.frame_rate) + " fps");
      {
        int now_bits = ecps_backend.share_bitrate_now.load(std::memory_order_relaxed);
        row(fan::tr("Bitrate"), fan::bitrate_text((now_bits > 0 ? now_bits : rt->screen_encoder.config_.bitrate) / 1000.0));
      }
      std::string used_encoder = rt->screen_encoder.encoder_.get_codec_name();
      // no name: it opens with the first captured picture
      row(fan::tr("Encoder"), used_encoder.empty() ? std::string("-") : used_encoder + " (" +
        (rt->screen_encoder.encoder_.uses_gpu_frames() ? fan::tr("GPU frames") : fan::tr("CPU frames")) + ")");
      row(fan::tr("Scaling"), fan::graphics::get_scaling_quality_name(rt->screen_encoder.config_.scaling_quality));
#if defined(_WIN32)
      row(fan::tr("Capture source"), rt->screen_encoder.mdscr.target_window.load() ? fan::tr("window") : fan::tr("screen"));
      row(fan::tr("HDR tone map"), rt->screen_encoder.mdscr.hdr_active.load() ? fan::tr("on") : fan::tr("off"));
#endif
      row(fan::tr("Capture time"), number(stage_times.capture.ms.load(), 2) + " ms");
      row(fan::tr("Encode time"), number(stage_times.encode.ms.load(), 2) + " ms");
      row(fan::tr("Bitrate lowered"), number(ecps_backend.share_congestion.scale.load(std::memory_order_relaxed) * 100.f, 0) + "% now, " +
        std::to_string(ecps_backend.share_congestion.cuts.load(std::memory_order_relaxed)) + " times" +
        (ecps_backend.share_congestion.cut_here.load(std::memory_order_relaxed) ? ", the upload is full" : ""));
      row(fan::tr("Sending"), fan::trf("{} kbit/s, {} packets/s ({} total)", number(debug_sample.share_kbps, 0), number(debug_sample.share_pps, 0),
        (unsigned long long)debug_sample.share_packets));
      graph("Sending", debug_sample.share_kbps_history, "kbit/s");
      graph("Frames encoded", debug_sample.share_fps_history, "fps");
      }

      settings_section_icon(icon_e::chip, fan::tr("Decoder (this computer watches)"));
      if (!watch_active && debug_sample.view_pps <= 0.5f) {
        gui::text_disabled(fan::tr("Not watching now"));
      }
      else {
      row(fan::tr("Picture"), size_text(rt->screen_decoder.decoded_size.x, rt->screen_decoder.decoded_size.y));
      row(fan::tr("Decode time"), number(stage_times.decode.ms.load(), 2) + " ms");
      row(fan::tr("Receiving"), fan::trf("{} kbit/s, {} packets/s ({} total)", number(debug_sample.view_kbps, 0), number(debug_sample.view_pps, 0),
        (unsigned long long)debug_sample.view_packets));
      row(fan::tr("Frames put together"), fan::trf("{} /s ({} total)", number(debug_sample.assembled_fps, 1), (unsigned long long)debug_sample.assembled));
      row(fan::tr("Frames decoded"), fan::trf("{} /s ({} total)", number(debug_sample.decoded_fps, 1), (unsigned long long)debug_sample.decoded));
      graph("Receiving", debug_sample.view_kbps_history, "kbit/s");
      graph("Frames decoded", debug_sample.decoded_fps_history, "fps");
      row(fan::tr("Decode failures"), std::to_string((unsigned long long)ecps_backend.view_decode_failed.load()));
      auto& stats = ecps_backend.view.m_stats;
      row(fan::tr("Frames dropped"), fan::trf("{} of {}", (unsigned long long)stats.Frame_Drop, (unsigned long long)stats.Frame_Total));
      row(fan::tr("Packets lost"), fan::trf("{} of {}, repaired frames {}", (unsigned long long)(stats.Packet_HeadDrop + stats.Packet_BodyDrop),
        (unsigned long long)stats.Packet_Total, (unsigned long long)stats.Frame_Corrected));
      // all that didn't come the first time, from the sharer to here. The connection's own count below tells what
      // of it was lost between the server and here
      auto& lost = ecps_backend.view.assembler.stats;
      row(fan::tr("Lost on all the way"), fan::trf("{} rebuilt, {} came again, {} gone", (unsigned long long)lost.rebuilt,
        (unsigned long long)lost.resent, (unsigned long long)lost.dropped_packets));
      row(fan::tr("Shown"), number(rt->displayed_fps, 0) + " fps");
      row(fan::tr("Held to even out"), number(ecps_backend.view_playout_ms.load(std::memory_order_relaxed), 0) + " ms");
      row(fan::tr("Mouse held back"), number(rt->host_cursor.held_ms(), 0) + " ms");
      for (const auto& [name, value] : rt->screen_decoder.debug_values()) {
        row(fan::tr(name.c_str()), value);
      }
      }
    }

    // where packets wait on their way, when they don't go straight to the system
    if (auto connection = fan::network::connection_debug(); !connection.empty()) {
      settings_section_icon(icon_e::chip, fan::tr("Connection"));
      for (const auto& [name, value] : connection) {
        row(fan::tr(name.c_str()), value);
      }
    }

    settings_section_icon(icon_e::chip, fan::tr("Voice chat"));
    for (const auto& [name, value] : voice_chat.debug_values([this](int channel, std::uint32_t session) {
      return session_label(ecps_backend_t::Protocol_ChannelID_t{ (uint16_t)std::max(channel, 0) }, session) + " " + std::to_string(session);
    })) {
      row(fan::tr(name.c_str()), value);
    }
    if (auto sound = fan::audio::debug(); !sound.empty()) {
      settings_section_icon(icon_e::chip, fan::tr("Sound"));
      for (const auto& [name, value] : sound) {
        row(fan::tr(name.c_str()), value);
      }
    }

    settings_section_icon(icon_e::chip, fan::tr("Channels"));
    if (ecps_backend.channel_info.empty()) {
      gui::text_wrapped_disabled(fan::tr("Not in any channel"));
    }
    for (const auto& channel : ecps_backend.channel_info) {
      std::string line = fan::trf("Channel {}", (long long)channel.channel_id.i) +
        (ecps_backend.is_hosting_channel(channel.channel_id) ? fan::tr("  hosting") : fan::tr("  member")) +
        (channel.is_streaming ? fan::tr(", streaming") : "") + (channel.is_viewing ? fan::tr(", watching") : "") +
        std::string(fan::tr(", host allows:")) +
        ((channel.flag & ecps_backend_t::ProtocolChannel::ScreenShare::ChannelFlag::InputControl) ? fan::tr(" mouse+keyboard") : "") +
        ((channel.flag & ecps_backend_t::ProtocolChannel::ScreenShare::ChannelFlag::MidiControl) ? " MIDI" : "") +
        ((channel.flag & (ecps_backend_t::ProtocolChannel::ScreenShare::ChannelFlag::InputControl |
          ecps_backend_t::ProtocolChannel::ScreenShare::ChannelFlag::MidiControl)) ? "" : fan::tr(" nothing"));
      gui::text_wrapped(line);
      auto sharing_now = ecps_backend.streamers_of(channel.channel_id);
      std::string names;
      for (std::uint32_t session : sharing_now) {
        names += (names.empty() ? "" : ", ") + session_label(channel.channel_id, session);
      }
      gui::text_wrapped(fan::trf("    sharing: {}", names.empty() ? std::string(fan::tr("nobody")) : names));
    }
    row(fan::tr("Watching"), watch_active ? session_label(ecps_backend_t::Protocol_ChannelID_t{ (uint16_t)watch_channel }, watch_source) : std::string(fan::tr("nobody")));

    settings_section_icon(icon_e::chip, fan::tr("MIDI"));
    row(fan::tr("Keyboard"), midi_io.is_open() ? fan::tr("connected") : fan::tr("not connected"));
    row(fan::tr("Keyboards found"), std::to_string((unsigned long long)midi_io.devices().size()));
    row(fan::tr("Playing notes here"), std::to_string((unsigned long long)debug_sample.voices));
    row(fan::tr("Sending to host"), midi_to_host.load() ? fan::tr("yes") : fan::tr("no"));
    row(fan::tr("Sending to viewers"), midi_to_viewers.load() ? fan::tr("yes") : fan::tr("no"));
    row(fan::tr("Viewers may play here"), allow_midi ? fan::tr("yes") : fan::tr("no"));
    all_shown = std::move(all);

    gui::end_child();
  }

void render_thread_t::ecps_gui_t::draw_host_cursor() {
    auto* rt = get_render_thread();
    stream_cursor_t::point_t pointer;
    // who controls the sharer's mouse sees it where it is, held back it is hard to steer
    if (!rt || rt->network_frame.get_image() == owner->engine.default_texture ||
      !rt->host_cursor.at(precise_now_ns(), input_forward.captured, pointer)) {
      return;
    }
    fan::vec2 frame_size = rt->network_frame.get_size() * 2;
    fan::vec2 frame_min = gui::get_window_pos() + fan::vec2(rt->network_frame.get_position()) - frame_size / 2;
    if (frame_size.x <= 0 || frame_size.y <= 0) {
      return;
    }
    fan::vec2 at = frame_min + fan::vec2(pointer.x * frame_size.x, pointer.y * frame_size.y);

    // an arrow, white with a dark edge so it shows on any picture
    f32_t scale = std::max(1.f, gui::get_frame_height() / 22.f);
    auto point = [&](f32_t x, f32_t y) { return fan::vec2(at.x + x * scale, at.y + y * scale); };
    auto* list = gui::get_window_draw_list();
    list->push_clip_rect(frame_min, frame_min + frame_size, true);
    std::uint32_t white = 0xffffffffu;
    std::uint32_t dark = 0xff000000u;
    // one arrow shape with one outline around it, so no edge runs across the inside
    const fan::vec2 shape[] = {
      point(0, 0), point(0, 17), point(4, 13), point(7.5f, 20.5f), point(10.5f, 19.f), point(7.f, 12.f), point(12, 12),
    };
    // filled as convex pieces: the concave fill split the notches wrongly and spilled white outside the arrow.
    // Head: the left edge to the notch, the notch to where the tail meets the head, and the right wing
    list->add_triangle_filled(shape[0], shape[1], shape[2], white);
    list->add_triangle_filled(shape[0], shape[2], shape[5], white);
    list->add_triangle_filled(shape[0], shape[5], shape[6], white);
    // the tail
    list->add_triangle_filled(shape[2], shape[3], shape[4], white);
    list->add_triangle_filled(shape[2], shape[4], shape[5], white);
    for (const auto& p : shape) {
      list->path_line_to(p);
    }
    list->path_stroke(dark, 1 /* closed */, 1.5f);
    list->pop_clip_rect();
  }

// ---- gui/stream_overlay.h

void render_thread_t::ecps_gui_t::debug_sample_t::history_t::push(f32_t value) {
        values[head] = value;
        head = (head + 1) % values.size();
      }