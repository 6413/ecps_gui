#pragma once

// A viewer's gamepad on its way to the sharer, as two mouse button messages with buttons no mouse has: the servers pass
// them on as they are. x is below zero in both, sharers of before leave such a place alone and don't know the button

namespace gamepad_packet {
  constexpr std::uint8_t buttons_key = 100, sticks_key = 101;

  // state of the message: false when the gamepad is gone
  inline fan::vec2si pack_buttons(const fan::gamepad_state_t& pad) {
    return {-1, (std::int32_t)(pad.buttons | (std::uint32_t)pad.left_trigger << 16 | (std::uint32_t)pad.right_trigger << 24)};
  }
  // the left stick's y loses its last bit to the sign
  inline fan::vec2si pack_sticks(const fan::gamepad_state_t& pad) {
    return {(std::int32_t)(0x80000000u | (std::uint32_t)(std::uint16_t)pad.left_x << 15 | (std::uint16_t)pad.left_y >> 1),
      (std::int32_t)((std::uint32_t)(std::uint16_t)pad.right_x << 16 | (std::uint16_t)pad.right_y)};
  }
  inline void unpack(std::uint8_t key, const fan::vec2si& pos, fan::gamepad_state_t& pad) {
    std::uint32_t x = (std::uint32_t)pos.x, y = (std::uint32_t)pos.y;
    if (key == buttons_key) {
      pad.buttons = (std::uint16_t)y;
      pad.left_trigger = (std::uint8_t)(y >> 16);
      pad.right_trigger = (std::uint8_t)(y >> 24);
    }
    else {
      pad.left_x = (std::int16_t)(std::uint16_t)(x >> 15);
      pad.left_y = (std::int16_t)(std::uint16_t)(x << 1);
      pad.right_x = (std::int16_t)(std::uint16_t)(y >> 16);
      pad.right_y = (std::int16_t)(std::uint16_t)y;
    }
  }
}
