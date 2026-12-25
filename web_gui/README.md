# ECPS web gui

The browser client built with fan's gui (ImGui on WebGPU) instead of Svelte: same look as the desktop app, same
gateway. The gateway, the protocol and `web/` are unchanged; this page replaces `web/dist`.

```
browser (fan gui, wasm) <-- WebSocket --> web/gateway <-- ECPS TCP/UDP --> ecps server
```

## Build

Needs fan next to this repo (or `FAN_DIR`), with fan's `web/setup.sh` run once.

```bash
source ../fan/third_party/fan/emsdk/emsdk_env.sh
./web_gui/build.sh --release
```

## Run

From `web/`, the gateway as usual with `WEB_DIST` pointing here:

```bash
cd web
WEB_DIST=../web_gui/dist ECPS_HOST=127.0.0.1 ECPS_PORT=43254 WEB_PASSWORD=choose-one npm run gateway
```

A stream link (`/#s=<key>`, made in the app with "Copy stream link") opens the page right in its maker's stream, without
the page's or the channel's password. The links start with `ECPS_WEB_ADDRESS`, set it for the server.

Video decoding (fan.web.video: H.264, HEVC and AV1 through WebCodecs) needs https or localhost, and the page needs a WebGPU browser.

## What it does

Gateway password, channel list with search, joining (locked channels ask for the password), users and who is live,
watching a stream (switch by clicking a live user, * Nobody to stop), chat with history, reply, edit, delete and pin,
pictures in the chat with a viewer (copy, save, open), files, code blocks with Copy, links and mentions, an unread
mark, voice chat (join, mute, deafen, per-person volume), notification sounds with a volume, sharing a screen or
camera with sound, drawing on the stream, a theme with presets and sliders, and full screen.

Not yet: remote control of the host, picture in picture, and inline markdown beyond code blocks and links.

Size (release): wasm 736 KiB (about 330 KiB brotli), js 165 KiB (37 KiB), fonts 503 KiB (180 KiB).
