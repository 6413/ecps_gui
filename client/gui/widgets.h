// Part of ecps_gui_t, included inside the struct by gui.h: the share button, drawn icons, icon and pill buttons, the splitter, the stream picture placement.

  struct stream_button_renderer_t {
    // Sharing is one action for the whole program and always goes into your own channel, so it doesn't depend on
    // which channel is selected, or on being in somebody else's
    static ecps_backend_t::Protocol_ChannelID_t own_channel() {
      for (const auto& channel : ecps_backend.channel_info) {
        if (ecps_backend.is_hosting_channel(channel.channel_id)) {
          return channel.channel_id;
        }
      }
      return ecps_backend_t::Protocol_ChannelID_t{ (uint16_t)-1 };
    }

    // Where sharing goes: the channel selected in the list when you are in it (any member can share into a channel),
    // else your own
    static ecps_backend_t::Protocol_ChannelID_t share_target() {
      if (auto* rt = render_thread_ptr.load(std::memory_order_acquire)) {
        auto selected = rt->ecps_gui.selected_channel_id;
        if (selected.i != (uint16_t)-1 && ecps_backend.is_channel_joined(selected)) {
          return selected;
        }
      }
      return own_channel();
    }

    static void set_sharing(bool on) {
      if (!on) {
        ecps_backend.share_comes_back.store(false);
        // a stop is final: nothing from before an update starts the share again
        auto* rt = render_thread_ptr.load(std::memory_order_acquire);
        if (rt) {
          rt->ecps_gui.resume_share.active = false;
        }
        if (ecps_backend.is_streaming_to_any_channel()) {
          fan::print("share: stopped");
          // a share dialog still waiting for a pick (Linux) goes away with the share
          if (rt) {
            rt->screen_encoder.cancel_capture_open();
          }
        }
        for (const auto& channel : ecps_backend.channel_info) {
          if (channel.is_streaming) {
            ecps_backend.set_channel_streaming(channel.channel_id, false);
          }
        }
        return;
      }
      auto own = share_target();
      if (own.i == (uint16_t)-1) {
        ecps_backend.share_comes_back.store(false);
        return;
      }
      ecps_backend.share.m_NetworkFlow.Bucket = 0;
      ecps_backend.share.m_NetworkFlow.TimerLastCallAt = fan::event::now();
      ecps_backend.share.m_NetworkFlow.TimerCallCount = 0;
      ecps_backend.share.CalculateNetworkFlowBucket();
      if (!ecps_backend.is_channel_streaming(own)) {
        fan::print("share: started into channel " + std::to_string(own.i));
      }
      ecps_backend.set_channel_streaming(own, true);
      ecps_backend.share_comes_back.store(false); // after it is on: in between the screen would be let go of
    }

    static const char* share_button_text(bool compact) {
      bool sharing = ecps_backend.is_streaming_to_any_channel();
      return sharing ? (compact ? fan::tr("Stop") : fan::tr("Stop sharing")) : (compact ? fan::tr("Share") : fan::tr("Share screen"));
    }

    // red stops, green starts, plain where another green one is in sight
    static std::uint32_t share_color(bool sharing, bool hovered, bool plain) {
      return sharing ? (hovered ? 0xff1212c9u : 0xff0d0d99u) : plain ? (hovered ? 0xff222222u : 0xff121212u) :
        hovered ? 0xff269c12u : 0xff1a720du;
    }

    // the channel argument is only kept for the callers, the button acts on your own channel
    static bool render_stream_toggle_button(ecps_backend_t::Protocol_ChannelID_t,
      fan::vec2 button_size = fan::vec2(200.0f, 0), bool compact = false, bool plain = false) {
      bool sharing = ecps_backend.is_streaming_to_any_channel();
      auto target = share_target();
      bool can_share = sharing || target.i != (uint16_t)-1;
      const char* text = share_button_text(compact);

      bool clicked = gui::pill_button("##share_toggle", sharing ? icon_e::stop : icon_e::monitor, text,
        share_color(sharing, false, plain), share_color(sharing, true, plain), can_share, button_size.x, button_size.y);
      if (gui::is_item_hovered(gui::hovered_flags_allow_when_disabled)) {
        if (!can_share) {
          gui::set_tooltip(fan::tr("Join a channel first"));
        }
        else if (!sharing) {
          std::string where = fan::tr("your channel");
          for (const auto& channel : ecps_backend.available_channels) {
            if (channel.channel_id.i == target.i && !ecps_backend.is_hosting_channel(target)) {
              where = channel.name;
            }
          }
          gui::set_tooltip(fan::trf("Share into {}", where));
        }
      }

      if (clicked && can_share) {
        set_sharing(!sharing);
      }
      return clicked;
    }

    static bool render_centered_stream_button(ecps_backend_t::Protocol_ChannelID_t channel_id,
      fan::vec2 available_area,
      fan::vec2 window_content_size,
      f32_t bottom_margin = 50.0f) {
      fan::vec2 button_size(gui::pill_button_width(share_button_text(false)), gui::get_frame_height());

      fan::vec2 button_pos = fan::vec2(
        (available_area.x - button_size.x) / 2,
        window_content_size.y - button_size.y - bottom_margin
      );

      gui::set_cursor_pos(button_pos);
      return render_stream_toggle_button(channel_id, button_size);
    }
  };

  // the icons and the buttons that draw them are in fan (gui_base.ixx)
  using icon_e = gui::icon_e;
  using icon_style_e = gui::icon_button_style_t;

  struct network_frame_helper_t {
    #undef This
    #define This OFFSETLESS(this, ecps_gui_t, network_frame_helper) 
    // Zoom: Ctrl+wheel over the stream zooms at the mouse (in full screen the wheel alone does), dragging with the
    // middle button (or Ctrl+left) moves the zoomed picture, Ctrl+middle click (in full screen the middle button)
    // goes back to the whole picture
    f32_t zoom = 1.f;
    fan::vec2 offset = 0;
    static constexpr f32_t native_up_to = 1.04f; // an area this much bigger than the stream shows it at its own size

    // the picture's center (in the stream area) and half size as last placed
    fan::vec2 shown_position = 0;
    fan::vec2 shown_half = 0;
    // the own preview in the corner: being dragged, where the mouse took it, the mouse on it (no clicks to the stream)
    bool own_dragging = false;
    fan::vec2 own_grab = 0;
    bool own_hovered = false;
    // the wheel stays the preview's for a moment after a turn: a smaller one slides out from under the mouse, the next
    // turn then zoomed the stream instead
    std::chrono::steady_clock::time_point own_wheel_until{};
    // its place in the stream area (min == max: not shown), the black bars leave it out
    fan::vec2 own_min = 0, own_max = 0;

    void setup_network_frame(fan::vec2 available_area, bool fullscreen = false) {
      auto rt = get_render_thread();
      if (!rt) return;

      fan::vec2 center = available_area / 2;
      fan::vec2 fitted_size = gui::fit_size(
        available_area, rt->screen_decoder.decoded_size);

      // called inside the stream's window: its top left is the stream's
      auto& io = gui::get_io();
      fan::vec2 origin = gui::get_window_pos();
      fan::vec2 mouse = fan::vec2(io.MousePos) - origin;
      bool over = gui::is_window_hovered() && mouse.x >= 0 && mouse.y >= 0 && mouse.x <= available_area.x && mouse.y <= available_area.y;
      bool ctrl = engine.window.is_key_down(fan::key_left_control) || engine.window.is_key_down(fan::key_right_control);
      // in full screen there is nothing else for the wheel to do: it zooms without Ctrl
      bool zoom_mod = ctrl || fullscreen;
      if (over && rt->network_frame.get_image() != engine.default_texture) {
        gui::use_ctrl_wheel();
      }
      // the wheel over your own preview makes it bigger or smaller (where it was last frame)
      bool over_own_before = over && own_max.x > own_min.x && mouse.x >= own_min.x && mouse.y >= own_min.y &&
        mouse.x <= own_max.x && mouse.y <= own_max.y;
      bool own_wheel = over_own_before || (over && own_max.x > own_min.x && std::chrono::steady_clock::now() < own_wheel_until);
      if (own_wheel && io.MouseWheel != 0.f) {
        This->own_preview_size = std::clamp(This->own_preview_size * std::pow(1.12f, io.MouseWheel), 0.08f, 0.6f);
        own_wheel_until = std::chrono::steady_clock::now() + std::chrono::milliseconds(700);
        This->save_ui_config();
      }
      else if (over && zoom_mod && io.MouseWheel != 0.f) {
        f32_t old_zoom = zoom;
        zoom = std::clamp(zoom * std::pow(1.15f, io.MouseWheel), 1.f, 10.f);
        fan::vec2 at = center + offset;
        at = mouse + (at - mouse) * (zoom / old_zoom);
        offset = at - center;
      }
      if (over && !own_dragging && !own_hovered && zoom > 1.f && (gui::is_mouse_dragging(2, 2.f) || (zoom_mod && gui::is_mouse_dragging(0, 2.f)))) {
        offset += fan::vec2(io.MouseDelta);
      }
      if (over && zoom_mod && fan::window::is_mouse_clicked(2)) {
        zoom = 1.f;
      }
      if (zoom <= 1.f) {
        offset = 0;
      }
      // the picture keeps covering the area it can
      fan::vec2 half = fitted_size * zoom;
      fan::vec2 limit(std::max(0.f, half.x - available_area.x * 0.5f), std::max(0.f, half.y - available_area.y * 0.5f));
      offset = fan::vec2(std::clamp(offset.x, -limit.x, limit.x), std::clamp(offset.y, -limit.y, limit.y));

      // Close to its own size (an area up to 4% bigger than the stream): pixel for pixel instead,
      // on whole pixels. Stretched a few percent, or on half a pixel, every letter of a text on it went soft. Up to
      // 12% left a wide empty border around a 1080p stream in a 1440p window: past 4% it fills the area.
      // Not with a gap at the left and right of it: a side panel takes that (process_stream_settings), with none open
      // the picture is stretched over it
      fan::vec2 position = center + offset;
      fan::vec2 native = fan::vec2(rt->screen_decoder.decoded_size) * 0.5f;
      if (zoom <= 1.f && native.x > 0.f && native.y > 0.f) {
        f32_t scale = half.x / native.x;
        bool gap = half.x * 2.f >= available_area.x - 1.f && available_area.x - native.x * 2.f > 2.f;
        if (!gap && scale >= 0.97f && scale <= native_up_to && native.x * 2.f <= available_area.x + 1.f && native.y * 2.f <= available_area.y + 1.f) {
          half = native;
        }
      }
      fan::vec2 corner = position - half;
      position = fan::vec2(std::round(corner.x), std::round(corner.y)) + half;
      rt->network_frame.set_position(position);
      // where the picture is, for the pointer over it and remote control (render_stream_area)
      shown_position = position;
      shown_half = half;
      if (rt->network_frame.get_image() != engine.default_texture) {
        rt->network_frame.set_size(half);
      }
      else {
        rt->network_frame.set_size(fan::vec2(0, 0));
      }
      // your own screen small in the bottom right corner of the shown picture (of the area when zoomed past it).
      // Dragging it with the left button moves it, it stays where it is let go
      fan::vec2 own_size = fan::vec2(rt->own_decoder.decoded_size);
      // With nobody watched it sits in the corner of the empty area
      bool picture = rt->network_frame.get_image() != engine.default_texture;
      if (This->own_in_corner() &&
        rt->own_frame.get_image() != engine.default_texture && own_size.x > 0.f && own_size.y > 0.f) {
        fan::vec2 own_half = gui::fit_size(available_area * This->own_preview_size, own_size);
        // own_preview_at: 0 at the left/top edge of the area, 1 at the right/bottom one, so at an edge it stays there
        // when the window or the preview changes size. Not set: the bottom right corner of the shown picture
        fan::vec2 inside_max = available_area;
        if (picture) {
          inside_max = fan::vec2(std::min(position.x + half.x, available_area.x), std::min(position.y + half.y, available_area.y));
        }
        fan::vec2 at = This->own_preview_at;
        fan::vec2 room(std::max(available_area.x - own_half.x * 2.f, 1.f), std::max(available_area.y - own_half.y * 2.f, 1.f));
        fan::vec2 own_center = inside_max - own_half - 12.f;
        if (at.x >= 0.f && at.y >= 0.f) {
          own_center = own_half + room * at;
        }
        bool over_own = over && std::abs(mouse.x - own_center.x) <= own_half.x && std::abs(mouse.y - own_center.y) <= own_half.y;
        // Ctrl+drag still pans the zoomed stream; in full screen a plain drag moves the preview too
        if (over_own && !ctrl && fan::window::is_mouse_clicked(0)) {
          own_dragging = true;
          own_grab = own_center - mouse;
        }
        if (own_dragging) {
          own_center = mouse + own_grab;
        }
        own_center = fan::vec2(
          std::clamp(own_center.x, own_half.x, std::max(own_half.x, available_area.x - own_half.x)),
          std::clamp(own_center.y, own_half.y, std::max(own_half.y, available_area.y - own_half.y)));
        if (own_dragging && !io.MouseDown[0]) {
          own_dragging = false;
          This->own_preview_at = fan::vec2(std::clamp((own_center.x - own_half.x) / room.x, 0.f, 1.f),
            std::clamp((own_center.y - own_half.y) / room.y, 0.f, 1.f));
          This->save_ui_config();
        }
        own_hovered = over_own || own_dragging;
        if (over_own && fan::window::is_mouse_clicked(1)) {
          gui::open_popup("##own_preview_menu");
        }
        if (gui::begin_popup("##own_preview_menu")) {
          if (gui::menu_item(fan::tr("Hide own preview"))) {
            This->own_preview_corner = false;
            This->save_ui_config();
          }
          if (gui::menu_item(fan::tr("Reset place and size"))) {
            This->own_preview_at = fan::vec2(-1.f);
            This->own_preview_size = 0.25f;
            This->save_ui_config();
          }
          gui::text_disabled(fan::tr("Turn it back on in Stream settings"));
          gui::end_popup();
        }
        rt->own_frame.set_position(fan::vec2(std::round(own_center.x), std::round(own_center.y)));
        rt->own_frame.set_size(own_half);
        own_min = own_center - own_half;
        own_max = own_center + own_half;
      }
      else {
        own_dragging = false;
        own_hovered = false;
        rt->own_frame.set_size(fan::vec2(0, 0));
        own_min = own_max = 0;
      }
    }
  }network_frame_helper;
  #undef This
  #define This this
