// The stream's window and the pen on it (gui/stream_window.h, gui/pen.h)
#include "gui_std.h" // precompiled, first
#include "ecps_app.h"

// ---- gui/stream_window.h

void render_thread_t::ecps_gui_t::report_viewer_loss(std::uint8_t percent) {
    backend_queue([percent]() -> fan::event::task_t {
      co_await ecps_backend.report_loss(percent);
      });
  }

void render_thread_t::ecps_gui_t::request_idr_reset() {
    backend_queue([]() -> fan::event::task_t {
      co_await ecps_backend.request_idr_reset();
      });
  }

void render_thread_t::ecps_gui_t::render_mini_player() {
    auto* viewport = gui::get_main_viewport();
    gui::set_next_window_pos(fan::vec2(viewport->work_pos.x, viewport->work_pos.y));
    gui::set_next_window_size(fan::vec2(viewport->work_size.x, viewport->work_size.y));
    gui::push_style_var(gui::style_var_window_padding, fan::vec2(0, 0));
    gui::push_style_var(gui::style_var_window_border_size, 0.0f);
    gui::push_style_var(gui::style_var_window_rounding, 0.0f);
    bool shown = gui::begin("##MiniPlayer", nullptr,
      gui::window_flags_no_docking |
      gui::window_flags_no_saved_settings |
      gui::window_flags_no_move |
      gui::window_flags_no_collapse |
      gui::window_flags_no_resize |
      gui::window_flags_no_title_bar |
      gui::window_flags_no_scrollbar |
      gui::window_flags_no_scroll_with_mouse |
      gui::window_flags_no_background);
    gui::pop_style_var(3);
    if (!shown) {
      gui::end();
      return;
    }
    fan::vec2 area = gui::get_content_region_avail();
    gui::set_viewport(owner->engine.orthographic_render_view);
    auto rt = get_render_thread();
    if (!rt) {
      gui::end();
      return;
    }
    network_frame_helper.setup_network_frame(area, false);
    bool has_picture = rt->network_frame.get_image() != owner->engine.default_texture;
    if (!has_picture) {
      const char* note = fan::tr("No stream");
      gui::set_cursor_pos((area - gui::calc_text_size(note)) * 0.5f);
      gui::text_disabled(note);
    }

    auto& io = gui::get_io();
    bool hovered = gui::is_window_hovered();
    f32_t button_size = 28.f;
    fan::vec2 button_at(area.x - button_size - 6.f, 6.f);
    bool over_button = false;
    if (hovered || mini_dragging) {
      gui::set_cursor_pos(button_at);
      if (gui::icon_button("##mini_player_back", icon_e::exit_fullscreen, fan::tr("Back to the full window (Esc)"), button_size, icon_style_e::overlay)) {
        gui::end();
        set_mini_player(false);
        return;
      }
      over_button = gui::is_item_hovered();
    }
    if (hovered && !over_button && gui::is_mouse_double_clicked(0)) {
      mini_dragging = false;
      gui::end();
      set_mini_player(false);
      return;
    }
    // resized by its edges and corners: the window has no frame, so Windows gives it none to drag. The mouse is read
    // in screen pixels (the window's position plus where in it), the window moves under it while the left or top
    // edge is dragged
    fan::vec2 window_at = owner->engine.window.get_position();
    fan::vec2 mouse_in = fan::vec2(io.MousePos) - fan::vec2(viewport->pos.x, viewport->pos.y);
    fan::vec2 window_size = fan::vec2(viewport->size.x, viewport->size.y);
    int edges = mini_resize_edges;
    // Wayland: the window keeps its frame (a program can't move its own window there), the frame moves and sizes it
    bool own_frame = !owner->engine.window.is_wayland();
    if (!edges && own_frame && hovered && !over_button && !mini_dragging) {
      constexpr f32_t grip = 7.f;
      edges = (mouse_in.x < grip ? 1 : 0) | (mouse_in.x > window_size.x - grip ? 2 : 0) |
        (mouse_in.y < grip ? 4 : 0) | (mouse_in.y > window_size.y - grip ? 8 : 0);
    }
    if (edges) {
      bool horizontal = edges & 3, vertical = edges & 12;
      bool falling = ((edges & 1) && (edges & 4)) || ((edges & 2) && (edges & 8));
      gui::set_mouse_cursor(horizontal && vertical ? (falling ? gui::mouse_cursor_resize_nwse : gui::mouse_cursor_resize_nesw) :
        horizontal ? gui::mouse_cursor_resize_ew : gui::mouse_cursor_resize_ns);
      if (!mini_resize_edges && io.MouseClicked[0]) {
        mini_resize_edges = edges;
        mini_resize_mouse = window_at + mouse_in;
        mini_resize_pos = window_at;
        mini_resize_size = window_size;
      }
    }
    if (mini_resize_edges) {
      if (!io.MouseDown[0]) {
        mini_resize_edges = 0;
        mini_player_size = owner->engine.window.get_size();
        save_ui_config();
      }
      else {
        fan::vec2 moved = window_at + mouse_in - mini_resize_mouse;
        fan::vec2 pos = mini_resize_pos;
        fan::vec2 size = mini_resize_size;
        constexpr f32_t min_width = 160.f, min_height = 90.f;
        if (mini_resize_edges & 2) {
          size.x = std::max(min_width, mini_resize_size.x + moved.x);
        }
        if (mini_resize_edges & 1) {
          size.x = std::max(min_width, mini_resize_size.x - moved.x);
          pos.x = mini_resize_pos.x + mini_resize_size.x - size.x;
        }
        if (mini_resize_edges & 8) {
          size.y = std::max(min_height, mini_resize_size.y + moved.y);
        }
        if (mini_resize_edges & 4) {
          size.y = std::max(min_height, mini_resize_size.y - moved.y);
          pos.y = mini_resize_pos.y + mini_resize_size.y - size.y;
        }
        fan::vec2i new_size((int)size.x, (int)size.y);
        if (new_size != owner->engine.window.get_size()) {
          if (pos.x != window_at.x || pos.y != window_at.y) {
            owner->engine.window.set_position(pos);
          }
          owner->engine.window.set_size(new_size);
        }
      }
      gui::end();
      return;
    }
    // the mouse is read in the window: moving the window by the mouse's way from where it was grabbed keeps it there
    if (own_frame && hovered && !over_button && io.MouseClicked[0]) {
      mini_dragging = true;
      mini_grab = fan::vec2(io.MousePos) - fan::vec2(viewport->pos.x, viewport->pos.y);
    }
    if (!io.MouseDown[0]) {
      mini_dragging = false;
    }
    if (mini_dragging) {
      fan::vec2 mouse = fan::vec2(io.MousePos) - fan::vec2(viewport->pos.x, viewport->pos.y);
      fan::vec2 moved = mouse - mini_grab;
      if (moved.x != 0.f || moved.y != 0.f) {
        owner->engine.window.set_position(owner->engine.window.get_position() + moved);
      }
    }
    gui::end();
  }

void render_thread_t::ecps_gui_t::render_fullscreen_stream() {
    auto* viewport = gui::get_main_viewport();
    fan::vec2 window_pos = fan::vec2(viewport->work_pos.x, viewport->work_pos.y);
    fan::vec2 window_size = fan::vec2(viewport->work_size.x, viewport->work_size.y);
    // what is docked on the left side shows on the left here too, the stream starts after it
    f32_t left_width = 0.f;
    if (!panels_on(-2).empty()) {
      left_width = std::clamp(side_left_width, 250.f, std::max(250.f, window_size.x * 0.4f));
      render_fullscreen_left_panel(window_pos, fan::vec2(left_width, window_size.y));
      window_pos.x += left_width;
      window_size.x -= left_width;
    }
    gui::set_next_window_pos(window_pos);
    gui::set_next_window_size(window_size);
    gui::set_next_window_bg_alpha(1.0f);

    gui::push_style_var(gui::style_var_window_padding, fan::vec2(0, 0));
    gui::push_style_var(gui::style_var_window_border_size, 0.0f);
    gui::push_style_var(gui::style_var_window_rounding, 0.0f);
    gui::push_style_var(gui::style_var_item_spacing, fan::vec2(0, 0));
    gui::push_style_var(gui::style_var_frame_padding, fan::vec2(0, 0));

    if (gui::begin("##FullscreenStream", nullptr,
      gui::window_flags_no_docking |
      gui::window_flags_no_saved_settings |
      gui::window_flags_no_move |
      gui::window_flags_no_collapse |
      gui::window_flags_no_resize |
      gui::window_flags_no_title_bar |
      gui::window_flags_no_scrollbar |
      gui::window_flags_no_scroll_with_mouse |
      gui::window_flags_no_background)) {

      fan::vec2 window_content_size = gui::get_content_region_avail();

      gui::set_viewport(owner->engine.orthographic_render_view);

      fan::vec2 stream_area = window_content_size;
      bool panel_open = stream_settings.show_in_stream_view && !panels_on(-1).empty();
      bool panel_shown = panel_open && !fullscreen_panel_hidden;
      if (panel_shown) {
        stream_area.x -= stream_settings.settings_panel_width;
      }

      auto rt = get_render_thread();
      if (!rt) {
        gui::pop_style_var(5);
        gui::end();
        return;
      }

      network_frame_helper.setup_network_frame(stream_area, true);
      render_fps_counter(stream_area.x);
      draw_host_cursor();
      draw_pen();
      draw_own_corner_strokes();

      gui::pop_style_var(5);
      render_people(gui::get_window_pos(), gui::get_window_pos() + stream_area, false);

      if (left_width > 0.f) {
        // the right edge of the left panel can be dragged to make it wider or narrower
        gui::set_cursor_pos(fan::vec2(0, 0));
        gui::invisible_button("##fullscreen_left_edge", fan::vec2(6.f, window_content_size.y));
        bool left_active = gui::is_item_active();
        if (gui::is_item_hovered() || left_active) {
          gui::set_mouse_cursor(gui::mouse_cursor_resize_ew);
        }
        if (left_active && !fullscreen_left_was_active) {
          fullscreen_left_drag = left_width;
        }
        if (left_active) {
          fullscreen_left_drag += gui::get_io().MouseDelta.x;
          side_left_width = std::clamp(fullscreen_left_drag, 250.f, viewport->work_size.x * 0.4f);
        }
        else if (fullscreen_left_was_active) {
          save_side_panel_layout();
        }
        fullscreen_left_was_active = left_active;
      }

      if (panel_shown) {
        // the left edge of the panel can be dragged to make it wider or narrower, and to the screen's edge to hide it
        gui::set_cursor_pos(fan::vec2(stream_area.x - 3.f, 0));
        gui::invisible_button("##fullscreen_panel_edge", fan::vec2(6.f, window_content_size.y));
        bool edge_active = gui::is_item_active();
        if (gui::is_item_hovered() || edge_active) {
          gui::set_mouse_cursor(gui::mouse_cursor_resize_ew);
        }
        if (edge_active && !fullscreen_edge_was_active) {
          fullscreen_drag_width = stream_settings.settings_panel_width;
        }
        if (edge_active) {
          fullscreen_drag_width -= gui::get_io().MouseDelta.x;
          stream_settings.settings_panel_width = std::clamp(fullscreen_drag_width, 250.f, window_content_size.x * 0.6f);
          if (fullscreen_drag_width < side_hide_below) {
            // let go here and it hides
            fan::vec2 a = gui::get_window_pos() + fan::vec2(stream_area.x, 0.f);
            fan::vec2 b = a + fan::vec2(stream_settings.settings_panel_width, window_content_size.y);
            auto* front = gui::get_foreground_draw_list();
            front->add_rect_filled(a, b, 0x90000000u);
            const char* note = fan::tr("Release to hide");
            fan::vec2 size = gui::calc_text_size(note);
            front->add_text((a + b) * 0.5f - size * 0.5f, 0xffffffffu, note);
          }
        }
        else if (fullscreen_edge_was_active && fullscreen_drag_width < side_hide_below) {
          fullscreen_panel_hidden = true;
        }
        fullscreen_edge_was_active = edge_active;
        // the top bar that comes down over the top: the panel moves under it so its tabs stay usable
        f32_t under_bar = std::clamp(autohide_bar_bottom - gui::get_window_pos().y, 0.f, window_content_size.y * 0.5f);
        gui::set_cursor_pos(fan::vec2(stream_area.x, under_bar));
        gui::push_style_var(gui::style_var_window_padding, fan::vec2(10.f, 10.f));
        gui::push_style_var(gui::style_var_item_spacing, fan::vec2(8.f, 4.f));
        gui::push_style_var(gui::style_var_frame_padding, fan::vec2(6.f, 4.f));
        begin_docked_panel("##fullscreen_settings_panel",
          fan::vec2(stream_settings.settings_panel_width, window_content_size.y - under_bar), 0);
        render_side_panel_content();
        gui::end_child();
        gui::pop_style_var(3);
      }

      if (panel_open && fullscreen_panel_hidden) {
        render_fullscreen_grip(window_content_size);
      }
      if (!panel_open) {
        fullscreen_panel_hidden = false;
      }

      auto& io = gui::get_io();
      auto now = std::chrono::steady_clock::now();
      f32_t frame_height = gui::get_frame_height();
      f32_t zone = frame_height * 3.f;
      bool mouse_near = io.MousePos.x >= window_pos.x && io.MousePos.x <= window_pos.x + window_size.x &&
        io.MousePos.y >= window_pos.y + window_size.y - zone && io.MousePos.y <= window_pos.y + window_size.y;
      bool has_picture = rt->network_frame.get_image() != owner->engine.default_texture;
      // a new unread message shows the bar for a moment, it doesn't keep it up
      bool unread = chat_unread();
      static bool was_unread = false;
      bool new_unread = unread && !was_unread;
      was_unread = unread;
      if (mouse_near || !has_picture || new_unread) {
        fullscreen_toolbar_visible_until = now + std::chrono::milliseconds(1500);
      }
      f32_t target = now < fullscreen_toolbar_visible_until ? 1.f : 0.f;
    #if ecps_flicker_debug
      {
        static f32_t last_target = -1.f;
        if (target != last_target) {
          ecps_flick("full screen toolbar {} (mouse near {}, picture {}, new unread {})", target > 0.f ? "shown" : "hiding",
            mouse_near, has_picture, new_unread);
          last_target = target;
        }
      }
    #endif
      fullscreen_toolbar_alpha += (target - fullscreen_toolbar_alpha) * std::min(1.f, io.DeltaTime * 14.f);
      if (target == 0.f && fullscreen_toolbar_alpha < 0.02f) {
        fullscreen_toolbar_alpha = 0.f;
      }
      else {
        gui::push_style_var(gui::style_var_alpha, std::max(fullscreen_toolbar_alpha, 0.02f));

        gui::push_style_var(gui::style_var_frame_padding, fan::vec2(12, 8));

        stream_button_renderer_t::render_centered_stream_button(selected_channel_id, stream_area, window_content_size);

        gui::pop_style_var(1);

        f32_t icon_size = 24.0f;
        f32_t button_spacing = 10.0f;
        f32_t margin = 20.0f;

        bool pen_shown = has_picture && pen_stream() != 0;
        int buttons = (can_control_host() && has_picture ? 4 : 3) + (pen_shown ? 1 : 0);
        f32_t settings_x = stream_area.x - (icon_size + 12.f) * buttons - button_spacing * (buttons - 1) - margin;
        f32_t settings_y = window_size.y - icon_size - margin;
        gui::set_cursor_pos(fan::vec2(settings_x, settings_y));

        if (pen_shown) {
          render_pen_button(icon_size + 12.f, 0.f);
          gui::same_line(0, button_spacing);
        }
        if (render_game_button(icon_size + 12.f, 0.f)) {
          gui::same_line(0, button_spacing);
        }
        render_side_chat_button("##btn_fullscreen_chat", icon_size + 12.f);
        gui::same_line(0, button_spacing);
        render_side_settings_button("##btn_fullscreen_settings", icon_size + 12.f);

        gui::same_line(0, button_spacing);

        if (gui::icon_button("##btn_exit_fullscreen", icon_e::exit_fullscreen, fan::tr("Leave full screen"), icon_size + 12.f, icon_style_e::overlay)) {
          is_fullscreen_stream = false;
          owner->engine.window.set_windowed();
        }

        gui::pop_style_var();
      }
    }
    else {
      gui::pop_style_var(5);
    }

    gui::end();
  }

void render_thread_t::ecps_gui_t::render_fullscreen_left_panel(fan::vec2 pos, fan::vec2 size) {
    gui::set_next_window_pos(pos);
    gui::set_next_window_size(size);
    gui::push_style_var(gui::style_var_window_padding, fan::vec2(0, 0));
    gui::push_style_var(gui::style_var_window_border_size, 0.0f);
    gui::push_style_var(gui::style_var_window_rounding, 0.0f);
    if (gui::begin("##FullscreenLeftPanel", nullptr,
      gui::window_flags_no_docking |
      gui::window_flags_no_saved_settings |
      gui::window_flags_no_move |
      gui::window_flags_no_collapse |
      gui::window_flags_no_resize |
      gui::window_flags_no_title_bar |
      gui::window_flags_no_scrollbar |
      gui::window_flags_no_scroll_with_mouse)) {
      // the top bar that comes down over the top: the panel moves under it so its tabs stay usable
      f32_t under_bar = std::clamp(autohide_bar_bottom - pos.y, 0.f, size.y * 0.5f);
      gui::set_cursor_pos(fan::vec2(0, under_bar));
      gui::push_style_var(gui::style_var_window_padding, fan::vec2(10.f, 10.f));
      gui::push_style_var(gui::style_var_item_spacing, fan::vec2(8.f, 4.f));
      gui::push_style_var(gui::style_var_frame_padding, fan::vec2(6.f, 4.f));
      begin_docked_panel("##fullscreen_left_panel", fan::vec2(size.x, size.y - under_bar), 2);
      render_side_panel_content(-2);
      gui::end_child();
      gui::pop_style_var(3);
    }
    gui::end();
    gui::pop_style_var(3);
  }

void render_thread_t::ecps_gui_t::render_fullscreen_grip(fan::vec2 area) {
    f32_t width = side_grip_size;
    fan::vec2 origin = gui::get_window_pos();
    gui::set_cursor_pos(fan::vec2(area.x - width, 0.f));
    bool clicked = gui::invisible_button("##fullscreen_panel_grip", fan::vec2(width, area.y));
    bool active = gui::is_item_active();
    bool hot = gui::is_item_hovered() || active;
    fan::vec2 mouse = gui::get_io().MousePos;
    f32_t dragged = origin.x + area.x - mouse.x;
    if (hot) {
      gui::set_mouse_cursor(gui::mouse_cursor_resize_ew);
      if (!active) {
        gui::set_tooltip(fan::tr("Show the panel (click or drag to size)"));
      }
    }
    if (active && gui::is_mouse_dragging(0, 4.f)) {
      f32_t shown = std::clamp(dragged, 250.f, area.x * 0.6f);
      fan::vec2 a = origin + fan::vec2(area.x - shown, 0.f);
      fan::vec2 b = origin + area;
      auto* front = gui::get_foreground_draw_list();
      front->add_rect_filled(a, b, accent_alpha(accent_hover_u32, 0x40), 8.f);
      front->add_rect(a, b, accent_hover_u32, 8.f, 0, 2.f);
    }
    else if (fullscreen_grip_was_active && !active) {
      if (dragged > width * 2.f) {
        stream_settings.settings_panel_width = std::clamp(dragged, 250.f, area.x * 0.6f);
      }
      fullscreen_panel_hidden = false;
    }
    else if (clicked) {
      fullscreen_panel_hidden = false;
    }
    fullscreen_grip_was_active = active;

    // the tab: faded in with the mouse near the edge
    bool mouse_close = hot || (mouse.x > origin.x + area.x - 80.f && mouse.y >= origin.y && mouse.y <= origin.y + area.y);
    fullscreen_grip_alpha += ((mouse_close ? 1.f : 0.f) - fullscreen_grip_alpha) * std::min(1.f, gui::get_io().DeltaTime * 12.f);
    if (fullscreen_grip_alpha < 0.01f) {
      return;
    }
    auto faded = [&](std::uint32_t color) {
      return (color & 0x00ffffffu) | ((std::uint32_t)((color >> 24) * fullscreen_grip_alpha) << 24);
    };
    auto* list = gui::get_window_draw_list();
    fan::vec2 c = origin + fan::vec2(area.x - width * 0.5f, area.y * 0.5f);
    f32_t half_short = width * 0.5f - 1.f;
    list->add_rect_filled(c - fan::vec2(half_short, 36.f), c + fan::vec2(half_short, 36.f),
      faded(hot ? accent_alpha(accent_u32, 0x90) : 0x28ffffffu), half_short);
    f32_t arm = std::min(half_short * 0.75f, 4.f);
    fan::vec2 tip = c + fan::vec2(-arm * 0.5f, 0.f);
    std::uint32_t ink = faded(hot ? 0xffffffffu : 0xb0ffffffu);
    list->add_line(tip, tip + fan::vec2(arm, -arm), ink, 1.8f);
    list->add_line(tip, tip + fan::vec2(arm, arm), ink, 1.8f);
  }

void render_thread_t::ecps_gui_t::render_fps_counter(f32_t stream_width, f32_t font_size) {
    auto rt = get_render_thread();
    if (!rt || rt->network_frame.get_image() == owner->engine.default_texture) {
      return;
    }

    f32_t decoder_fps = rt->displayed_fps;
    std::string fps_text = fan::to_string(decoder_fps, 1);

    gui::push_font(gui::get_font(font_size));

    fan::vec2 text_size = gui::calc_text_size(fps_text);
    fan::vec2 bg_padding = fan::vec2(gui::get_font_size() * 0.4f, gui::get_font_size() * 0.2f);
    fan::vec2 fps_pos = fan::vec2(stream_width - text_size.x - 20, 10);

    gui::set_cursor_pos(fps_pos);

    fan::vec2 bg_min = gui::get_cursor_screen_pos() - bg_padding;
    fan::vec2 bg_max = bg_min + text_size + bg_padding * 2;

    gui::get_window_draw_list()->add_rect_filled(
      bg_min, bg_max,
      fan::color(0, 0, 0, 0.7f).get_gui_color(),
      gui::get_font_size() * 0.2f
    );

    gui::text(fan::color(0.5f, 1, 0.5f, 1), fps_text);
    gui::pop_font();
  }

std::uint8_t render_thread_t::ecps_gui_t::wanted_channel_flags() const {
    std::uint8_t flags = 0;
    if (stream_settings.input_control != 0) {
      flags |= ecps_backend_t::ProtocolChannel::ScreenShare::ChannelFlag::InputControl;
    }
    if (allow_midi) {
      flags |= ecps_backend_t::ProtocolChannel::ScreenShare::ChannelFlag::MidiControl;
    }
    return flags;
  }

void render_thread_t::ecps_gui_t::update_channel_flags() {
    auto now = std::chrono::steady_clock::now();
    bool refresh = now - flags_sent_at > std::chrono::seconds(10);
    std::uint8_t wanted = wanted_channel_flags();
    for (const auto& channel : ecps_backend.channel_info) {
      auto sent = sent_channel_flags.find((std::uint32_t)channel.channel_id.i);
      // anyone who shares lets others at their computer, not only the host. Taking it back is sent after the share too
      bool given = sent != sent_channel_flags.end() && sent->second != 0;
      if (!ecps_backend.is_hosting_channel(channel.channel_id) && !channel.is_streaming && !given) {
        continue;
      }
      if (!refresh && sent != sent_channel_flags.end() && sent->second == wanted) {
        continue;
      }
      sent_channel_flags[(std::uint32_t)channel.channel_id.i] = wanted;
      backend_queue([channel_id = channel.channel_id, session_id = channel.session_id, wanted]() -> fan::event::task_t {
        ecps_backend_t::Protocol_C2S_t::Channel_ScreenShare_Share_InformationToViewSetFlag_t rest;
        rest.ChannelID = channel_id;
        rest.ChannelSessionID = session_id;
        rest.Flag = wanted;
        (void)co_await ecps_expected(ecps_backend.tcp_write(
          ecps_backend_t::Protocol_C2S_t::Channel_ScreenShare_Share_InformationToViewSetFlag,
          &rest,
          sizeof(rest)
        ));
      });
    }
    if (refresh) {
      flags_sent_at = now;
    }
  }

void render_thread_t::ecps_gui_t::send_input_control_flag() {
    if (stream_settings.input_control == 0) {
      backend_queue([]() -> fan::event::task_t {
        host_input.close();
        co_return;
      });
    }
    // forgetting what was sent makes the next frame send it
    sent_channel_flags.clear();
  }

// ---- gui/pen.h

bool render_thread_t::ecps_gui_t::pen_target(ecps_backend_t::Protocol_ChannelID_t& channel_id, std::uint32_t& source, bool need_known) {
    // watching yourself: the picture is your own screen, the pen is for others' screens
    if (show_own_stream && ecps_backend.is_streaming_to_any_channel()) {
      return false;
    }
    for (const auto& channel : ecps_backend.channel_info) {
      if (!channel.is_viewing || (need_known && !ecps_backend.draw_known(channel.channel_id))) {
        continue;
      }
      channel_id = channel.channel_id;
      if (watch_active && watch_channel == (std::uint32_t)channel.channel_id.i) {
        source = watch_source;
        return true;
      }
      for (const auto& listed : ecps_backend.available_channels) {
        if (listed.channel_id.i == channel.channel_id.i) {
          source = (std::uint32_t)listed.host_session_id.i;
          return true;
        }
      }
    }
    return false;
  }

void render_thread_t::ecps_gui_t::pen_send(bool end) {
    auto& line = pen_line;
    if (line.pending.empty() || (line.sent_any && line.pending.size() < 2)) {
      return;
    }
    std::vector<fan::vec2> points = line.pending;
    ecps_backend.on_draw_piece((std::uint32_t)ecps_backend.session_id.i, line.source, line.id, line.color, line.width, 0, points);
    std::uint8_t flags = end ? ecps_backend_t::Protocol::DrawFlag_End : 0;
    backend_queue([channel = line.channel, source = line.source, id = line.id, color = line.color, width = line.width, flags, points]() -> fan::event::task_t {
      co_await ecps_backend.send_draw(ecps_backend_t::Protocol_ChannelID_t{ (uint16_t)channel }, source, id, color, width, flags, points);
    });
    fan::vec2 last = line.pending.back();
    line.pending.clear();
    line.pending.push_back(last);
    line.sent_any = true;
    line.sent_at = std::chrono::steady_clock::now();
  }

void render_thread_t::ecps_gui_t::pen_stop() {
    if (pen_line.active) {
      pen_send(true);
      pen_line = {};
    }
  }

void render_thread_t::ecps_gui_t::pen_start(fan::vec2 at, std::uint32_t channel, std::uint32_t source) {
    pen_line = {};
    pen_line.active = true;
    pen_line.id = pen_next_id++;
    pen_line.channel = channel;
    pen_line.source = source;
    pen_line.color = pen_colors[std::clamp(pen_color, 0, (int)std::size(pen_colors) - 1)];
    pen_line.width = (std::uint8_t)std::clamp(std::round(pen_size), 1.f, 40.f);
    pen_line.pending.push_back(at);
    pen_line.sent_at = std::chrono::steady_clock::now();
  }

bool render_thread_t::ecps_gui_t::pen_ready() {
    return pen_must_be_asked() ? pen_with_control && pen_asked_for == pen_stream() : pen_on;
  }

bool render_thread_t::ecps_gui_t::pen_must_be_asked() {
    return can_control_host() || fan::window::is_touch_used();
  }

std::uint64_t render_thread_t::ecps_gui_t::pen_stream() {
    ecps_backend_t::Protocol_ChannelID_t channel_id;
    std::uint32_t source = 0;
    return pen_target(channel_id, source) ? ((std::uint64_t)channel_id.i + 1) << 32 | source : 0;
  }

bool render_thread_t::ecps_gui_t::pen_in_use() {
    ecps_backend_t::Protocol_ChannelID_t channel_id;
    std::uint32_t source = 0;
    return pen_ready() && pen_target(channel_id, source);
  }

void render_thread_t::ecps_gui_t::pen_switch(bool on) {
    if (pen_must_be_asked()) {
      pen_with_control = on;
      pen_asked_for = pen_stream();
    }
    else {
      pen_on = on;
      save_ui_config();
    }
    if (on) {
      pen_show_tools();
    }
  }

void render_thread_t::ecps_gui_t::pen_show_tools() {
    pen_tools_until = std::chrono::steady_clock::now() + std::chrono::milliseconds(3000);
  }

void render_thread_t::ecps_gui_t::pen_clear(ecps_backend_t::Protocol_ChannelID_t channel_id, std::uint32_t source) {
    pen_line = {};
    ecps_backend.on_draw_piece((std::uint32_t)ecps_backend.session_id.i, source, 0, 0, 0, ecps_backend_t::Protocol::DrawFlag_Clear, {});
    backend_queue([channel = (std::uint32_t)channel_id.i, source]() -> fan::event::task_t {
      co_await ecps_backend.send_draw(ecps_backend_t::Protocol_ChannelID_t{ (uint16_t)channel }, source, 0, 0, 0,
        ecps_backend_t::Protocol::DrawFlag_Clear, {});
    });
  }

void render_thread_t::ecps_gui_t::draw_strokes(gui::draw_list_t* list, fan::vec2 min, fan::vec2 size, std::uint32_t source) {
    if (size.x <= 0 || size.y <= 0) {
      return;
    }
    auto strokes = ecps_backend.draw_strokes_of(source);
    bool live = pen_line.active && pen_line.source == source;
    if (strokes.empty() && !live) {
      return;
    }
    std::int64_t now = ecps_backend_t::draw_now_ms();
    f32_t scale = size.y / 1080.f;
    auto at = [&](fan::vec2 p) { return fan::vec2(min.x + p.x * size.x, min.y + p.y * size.y); };
    auto put = [&](const std::vector<fan::vec2>& points, std::uint32_t color, f32_t width, f32_t alpha) {
      if (points.empty() || alpha <= 0.f) {
        return;
      }
      std::uint32_t a = (std::uint32_t)(((color >> 24) & 0xffu) * alpha);
      std::uint32_t c = (color & 0x00ffffffu) | (a << 24);
      f32_t w = std::max(1.5f, width * scale);
      // round ends, so the pieces of a line join without notches
      list->add_circle_filled(at(points.front()), w * 0.5f, c);
      if (points.size() == 1) {
        return;
      }
      for (const auto& p : points) {
        list->path_line_to(at(p));
      }
      list->path_stroke(c, 0, w);
      list->add_circle_filled(at(points.back()), w * 0.5f, c);
    };
    list->push_clip_rect(min, min + size, true);
    for (const auto& stroke : strokes) {
      f32_t alpha = ecps_backend_t::draw_alpha(stroke, now);
      for (const auto& part : stroke.parts) {
        put(part, stroke.color, stroke.width, alpha);
      }
    }
    if (live) {
      put(pen_line.pending, pen_line.color, pen_line.width, 1.f);
    }
    list->pop_clip_rect();
  }

bool render_thread_t::ecps_gui_t::render_pen_tools(fan::vec2 frame_min, fan::vec2 frame_size, ecps_backend_t::Protocol_ChannelID_t channel_id, std::uint32_t source) {
    fan::vec2 restore = gui::get_cursor_screen_pos();
    f32_t button = gui::get_frame_height();
    f32_t gap = 6.f;
    std::size_t count = std::size(pen_colors);
    f32_t height = (count + 2) * button + (count + 1) * gap + 12.f;
    fan::vec2 window_min = gui::get_window_pos();
    fan::vec2 window_max = window_min + gui::get_window_size();
    f32_t x = std::max(frame_min.x, window_min.x + side_cover_left) + 10.f;
    f32_t top = std::max(frame_min.y, window_min.y);
    f32_t bottom = std::min(frame_min.y + frame_size.y, window_max.y);
    f32_t y = std::max(top + 10.f, (top + bottom - height) * 0.5f);
    auto* list = gui::get_window_draw_list();
    fan::vec2 strip_min(x, y), strip_max(x + button + 12.f, y + height);
    list->add_rect_filled(strip_min, strip_max, gui::with_style_alpha(0xb0101010u), 8.f);
    fan::vec2 at(x + 6.f, y + 6.f);
    for (std::size_t i = 0; i < count; ++i) {
      gui::set_cursor_screen_pos(at);
      gui::invisible_button(("##pen_color" + std::to_string(i)).c_str(), fan::vec2(button, button));
      if (gui::is_item_clicked()) {
        pen_color = (int)i;
        save_ui_config();
      }
      bool hot = gui::is_item_hovered();
      fan::vec2 center = at + fan::vec2(button, button) * 0.5f;
      if ((int)i == pen_color) {
        list->add_circle(center, button * 0.5f - 1.f, gui::with_style_alpha(0xffffffffu), 0, 2.f);
      }
      list->add_circle_filled(center, button * (hot ? 0.36f : 0.32f), gui::with_style_alpha(pen_colors[i]));
      list->add_circle(center, button * (hot ? 0.36f : 0.32f), gui::with_style_alpha(0x80808080u), 0, 1.f);
      at.y += button + gap;
    }
    gui::set_cursor_screen_pos(at);
    if (gui::icon_button("##pen_clear", icon_e::trash, fan::tr("Clear the drawings on this screen"), button, icon_style_e::overlay)) {
      pen_clear(channel_id, source);
    }
    at.y += button + gap;
    gui::set_cursor_screen_pos(at);
    if (gui::icon_button("##pen_close", icon_e::close, fan::tr("Stop drawing"), button, icon_style_e::overlay)) {
      pen_switch(false);
    }
    gui::set_cursor_screen_pos(restore);
    return gui::is_window_hovered() && gui::is_mouse_hovering_rect(strip_min, strip_max);
  }

void render_thread_t::ecps_gui_t::draw_own_corner_strokes() {
    fan::vec2 size = network_frame_helper.own_max - network_frame_helper.own_min;
    draw_strokes(gui::get_window_draw_list(), gui::get_window_pos() + network_frame_helper.own_min, size, (std::uint32_t)ecps_backend.session_id.i);
  }

void render_thread_t::ecps_gui_t::draw_pen() {
    auto* rt = get_render_thread();
    if (!rt || rt->network_frame.get_image() == owner->engine.default_texture) {
      pen_stop();
      return;
    }
    fan::vec2 frame_size = rt->network_frame.get_size() * 2;
    fan::vec2 frame_min = gui::get_window_pos() + fan::vec2(rt->network_frame.get_position()) - frame_size / 2;
    if (frame_size.x <= 0 || frame_size.y <= 0) {
      return;
    }
    ecps_backend_t::Protocol_ChannelID_t channel_id;
    std::uint32_t source = 0;
    if (!pen_target(channel_id, source)) {
      pen_stop();
      // your own screen shown: the lines the viewers draw on it
      if (show_own_stream && ecps_backend.is_streaming_to_any_channel()) {
        draw_strokes(gui::get_window_draw_list(), frame_min, frame_size, (std::uint32_t)ecps_backend.session_id.i);
      }
      return;
    }
    // what the pen draws on changed: the line ends
    if (pen_line.active && (pen_line.source != source || pen_line.channel != (std::uint32_t)channel_id.i)) {
      pen_stop();
    }
    draw_strokes(gui::get_window_draw_list(), frame_min, frame_size, source);
    if (!pen_must_be_asked()) {
      pen_with_control = false;
    }
    if (!pen_ready()) {
      pen_stop();
      return;
    }
    auto now = std::chrono::steady_clock::now();
    if (pen_line.active) {
      pen_show_tools();
    }
    f32_t tools = std::clamp(std::chrono::duration<f32_t>(pen_tools_until - now).count() / 0.3f, 0.f, 1.f);
    bool over_tools = false;
    if (tools > 0.f) {
      gui::push_style_var(gui::style_var_alpha, gui::get_style().Alpha * tools);
      over_tools = render_pen_tools(frame_min, frame_size, channel_id, source);
      gui::pop_style_var();
      if (over_tools) {
        pen_tools_until = std::max(pen_tools_until, now + std::chrono::milliseconds(3000));
      }
      if (!pen_ready()) { // its close button
        pen_stop();
        return;
      }
    }

    auto& io = gui::get_io();
    fan::vec2 mouse = gui::get_mouse_pos();
    fan::vec2 at((mouse.x - frame_min.x) / frame_size.x, (mouse.y - frame_min.y) / frame_size.y);
    // always ready, so only on the bare picture: not on the own preview in the corner or anything lying over the stream
    bool over = at.x >= 0.f && at.x <= 1.f && at.y >= 0.f && at.y <= 1.f && gui::is_window_hovered() && !over_tools &&
      !network_frame_helper.own_hovered && !gui::is_any_item_hovered() && !gui::is_any_popup_open();
    bool drawing = pen_line.active && !pen_line.dot_waits;

    if (io.MouseWheel != 0.f && !io.KeyCtrl && (drawing || (over && now >= network_frame_helper.own_wheel_until))) {
      if (drawing) {
        pen_wheel += io.MouseWheel;
        if (int steps = (int)pen_wheel) {
          pen_wheel -= (f32_t)steps;
          int count = (int)std::size(pen_colors);
          pen_color = ((pen_color - steps) % count + count) % count;
          // a line has one colour: the rest of it is a new one from where this one is
          if (pen_line.sent_any || pen_line.pending.size() > 1) {
            fan::vec2 last = pen_line.pending.back();
            pen_stop();
            pen_start(last, (std::uint32_t)channel_id.i, source);
          }
          else {
            pen_line.color = pen_colors[pen_color];
          }
          save_ui_config();
        }
      }
      else {
        pen_size = std::clamp(pen_size + io.MouseWheel * std::max(1.f, pen_size * 0.12f), 1.f, 40.f);
        save_ui_config();
      }
      pen_show_tools();
    }
    if (tools > 0.f && (over || drawing) && !io.KeyCtrl) {
      // what it draws with: a circle as big as the line
      f32_t radius = std::max(1.5f, std::round(pen_size) * frame_size.y / 1080.f) * 0.5f;
      std::uint32_t color = pen_colors[std::clamp(pen_color, 0, (int)std::size(pen_colors) - 1)];
      auto* list = gui::get_window_draw_list();
      auto faded = [&](std::uint32_t c) { return (c & 0x00ffffffu) | ((std::uint32_t)((c >> 24) * tools) << 24); };
      list->add_circle_filled(mouse, radius, faded(color));
      list->add_circle(mouse, radius + 1.f, faded(color == 0xffffffffu ? 0xff000000u : 0xffffffffu), 0, 1.f);
    }

    if (pen_line.dot_waits) {
      if (gui::is_mouse_double_clicked(0)) { // full screen, no dot
        pen_line = {};
        return;
      }
      if (!io.MouseClicked[0] && now - pen_line.released_at < std::chrono::milliseconds(350)) {
        return;
      }
      pen_stop();
    }
    if (!pen_line.active) {
      if (over && !io.KeyCtrl && io.MouseClicked[0]) {
        pen_wheel = 0.f;
        pen_start(at, (std::uint32_t)channel_id.i, source);
        pen_show_tools();
      }
      return;
    }
    at = fan::vec2(std::clamp(at.x, 0.f, 1.f), std::clamp(at.y, 0.f, 1.f));
    if (!io.MouseDown[0]) {
      pen_drew_line = pen_line.sent_any || pen_line.pending.size() > 1;
      if (pen_drew_line) {
        pen_stop();
      }
      else {
        pen_line.dot_waits = true;
        pen_line.released_at = now;
      }
      return;
    }
    fan::vec2 last = pen_line.pending.back();
    f32_t dx = (at.x - last.x) * frame_size.x;
    f32_t dy = (at.y - last.y) * frame_size.y;
    if (dx * dx + dy * dy >= 4.f) {
      pen_line.pending.push_back(at);
    }
    if (pen_line.pending.size() >= ecps_backend_t::Protocol::DrawPointsMax ||
      (pen_line.pending.size() >= 2 && now - pen_line.sent_at > std::chrono::milliseconds(40))) {
      pen_send(false);
    }
  }

void render_thread_t::ecps_gui_t::render_pen_button(f32_t frame_height, f32_t gap) {
    ecps_backend_t::Protocol_ChannelID_t channel_id;
    std::uint32_t source = 0;
    if (!pen_target(channel_id, source, false)) {
      return;
    }
    if (gap > 0.f) {
      gui::same_line(0, gap);
    }
    // a server older than v1.1.21 doesn't pass the lines on: the pen shows, greyed, so it is clear why it does nothing
    if (!ecps_backend.draw_known(channel_id)) {
      gui::begin_disabled(true);
      gui::icon_button("##btn_pen", icon_e::edit, "", frame_height, icon_style_e::overlay);
      gui::end_disabled();
      if (gui::is_item_hovered(gui::hovered_flags_allow_when_disabled)) {
        gui::set_tooltip(fan::tr("Drawing needs the server updated to v1.1.21 or newer"));
      }
      return;
    }
    if (gui::icon_button("##btn_pen", icon_e::edit, pen_ready() ? fan::tr("Drawing is on: drag on the stream. The wheel changes the size, with the button held the colour. Click to turn it off") : fan::tr("Draw on the stream: everyone watching it and the one sharing it see the lines"),
      frame_height, icon_style_e::overlay)) {
      pen_switch(!pen_ready());
    }
    if (pen_ready()) {
      fan::vec2 a = gui::get_item_rect_min();
      fan::vec2 b = gui::get_item_rect_max();
      gui::get_window_draw_list()->add_rect_filled(fan::vec2(a.x + 6.f, b.y - 2.f), fan::vec2(b.x - 6.f, b.y), accent_hover_u32, 1.f);
    }
  }