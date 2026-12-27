// The client's shared code without the gui (core_state.h) as the module ecps.core, compiled once. Its declarations
// stay attached to the global module (extern "C++"), the same entities a plain #include gives. The system headers
// come first, in the global module fragment, so nothing of them lands inside the module
module;

#include "gui_std.h"

#include "ecps_system.h"

export module ecps.core;

export import fan.fmt;
#if defined(FAN_WEB)
  export import fan;
  export import fan.graphics.video.screen;
  export import fan.graphics.stb;
  export import fan.graphics.webp;
#else
  // by name, not all of fan: only these and what they import are built (nix/fan-modules.sh), and an edit to another
  // module of fan leaves the client as it is
  export import fan.types;
  export import fan.types.vector;
  export import fan.types.color;
  export import fan.types.matrix;
  export import fan.types.fstring;
  export import fan.types.json;
  export import fan.types.compile_time_string;
  export import fan.math;
  export import fan.random;
  export import fan.time;
  export import fan.print;
  export import fan.print.error;
  export import fan.formatter;
  export import fan.utility;
  export import fan.memory;
  export import fan.crypto;
  export import fan.compression;
  export import fan.process;
  export import fan.event.types;
  export import fan.event;
  export import fan.io.file;
  export import fan.io.directory;
  export import fan.network;
  export import fan.network.socket;
  export import fan.network.crypto;
  export import fan.audio.stream;
  export import fan.window;
  export import fan.window.input;
  export import fan.window.input_common;
  export import fan.window.input_inject;
  export import fan.console;
  export import fan.file_dialog;
  export import fan.graphics.image_load;
  export import fan.graphics.common_context;
  export import fan.graphics.shapes.types;
  export import fan.graphics.shapes;
  export import fan.graphics.loco;
  export import fan.graphics;
  export import fan.graphics.gui.types;
  export import fan.graphics.gui.base;
  export import fan.graphics.gui;
  export import fan.graphics.gui.text_logger;
  export import fan.graphics.gui.settings_menu;
  export import fan.graphics.video;
  export import fan.graphics.video.screen;
  export import fan.graphics.stb;
  export import fan.graphics.webp;
#endif

using namespace fan::graphics;

// core_state.h leaves out its imports, a module has them above
#define ECPS_APP_MODULE 1

export extern "C++" {
#include "core_state.h"
}
