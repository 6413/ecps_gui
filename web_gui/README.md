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

Video decoding (WebCodecs) needs https or localhost, and the page needs a WebGPU browser.

## What it does

Gateway password, channel list with search, joining (locked channels ask for the password), users and who is live,
watching a stream (switch by clicking a live user), chat, setting the name, leaving.

Not yet (the Svelte page has them): sharing from the browser, stream audio, drawing, file transfer, editing chat.

Size (release): wasm 901 KiB (325 KiB brotli), js 160 KiB (36 KiB), fonts 503 KiB (180 KiB).
