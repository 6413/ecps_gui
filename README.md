every communication program sucks

code is made for easily flexible communication program

structural design of prot.h made by github.com/6413
client uses github.com/6413/fan for window related things

Supports changing video encoder and decoder in runtime.
Built in encoders and decoders:
  - OpenH264
  - X264
  - NVENC, NVCUVID

![image](https://github.com/user-attachments/assets/b5268106-993f-4d6a-a611-9c7bed6cc685)
![image](https://github.com/user-attachments/assets/d0f2ce5d-b866-4474-b4bc-d870fedc3a08)

## Linux

With Nix (any distro, NixOS included):

```bash
nix run github:6413/ecps_gui
```

Or installed, `ecps` then starts it. Updates made in the app stay, no need to upgrade the profile:

```bash
nix profile add github:6413/ecps_gui
```

On Arch and the distros built on it (Manjaro, EndeavourOS, CachyOS), as a pacman package:

```bash
git clone --depth 1 https://github.com/6413/ecps_gui
cd ecps_gui/arch
makepkg -si
```

Run `makepkg -si` there again to update, it builds the newest ecps_gui and fan.

## Audio

The host can share what the computer is playing ("Share audio" next to the stream button or in
Stream Settings), viewers turn it on and off with "Play audio". Audio is Opus, 48 kHz stereo in
20 ms packets, sent over UDP next to the video.

- Windows: WASAPI loopback of the default output device.
- Linux: the monitor of the default PulseAudio/PipeWire sink.

## Remote control

The host picks "Mouse + Keyboard" under Input Control, viewers then click the stream to control it.
Control turns off when the stream stops.

- Windows: SendInput. Windows doesn't let it reach programs running as administrator.
- Linux X11: XTest (libXtst).
- Linux Wayland: a virtual mouse and keyboard through `/dev/uinput`, which needs write access, e.g.
  `sudo setfacl -m u:$USER:rw /dev/uinput` or a udev rule. On several monitors the compositor
  decides how the virtual mouse maps to them.

## Web version

The same client also runs in a browser: fan builds it for the browser, there is no separate web
code. The ecps server gives out the page itself and passes the page's connections on to its own port.

The page is in `web/`, built. With that folder next to the server (or above it, as in this
repository) the server prints `web page: http://127.0.0.1:8080` when it starts. Open that on the
same machine. Other devices need https in front of it, browsers ask for that: `nix/oracle-web-setup.sh`
sets up Caddy on a Linux server.

| Setting (environment) | |
| --- | --- |
| `ECPS_WEB=0` | no web page |
| `ECPS_WEB_DIR` | where the page is |
| `WEB_HOST`, `WEB_PORT` | where it listens, `127.0.0.1` and `8080` |
| `ECPS_WEB_ADDRESS` | the page's own address, stream links start with it |

It needs a browser with WebGPU and WebCodecs: Chrome, Edge and other Chromium browsers.

After changing the client, build the page again, on Linux or in WSL. `FAN` is a checkout of fan
where `bash web/setup.sh` has run once:

```bash
FAN=~/fan bash nix/build-web.sh
```
