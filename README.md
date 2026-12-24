# PenBridge (Windows)

PenBridge turns an Android tablet + pen into a wireless pen for your Windows PC
over your local Wi‑Fi. It is the **Windows receiver**; the tablet runs the
separate **PenBridge Android** app (the client).

No cloud, no account — the tablet connects straight to this PC on your LAN.

## What it does

PenBridge has three modes, chosen on the tablet:

1. **Whiteboard / document** — a clean, borderless-capable window (Direct2D) that
   mirrors the tablet's strokes. Ideal to **share just this one window** in a
   video call instead of your whole screen. It can also show a **PDF or image**
   that you opened on the tablet: the tablet sends each page as a picture, and
   your pen strokes are drawn live on top, perfectly aligned to the page.
2. **Graphics tablet** — the tablet's pen is injected as a **real Windows pen
   pointer** into whatever app is focused (OneNote, Photoshop, PowerPoint, …).
   Uses the user-mode synthetic-pointer API — **no driver to install**.
3. **Mirror (desktop → tablet)** — the tablet shows a **live view of a chosen
   monitor** and you draw directly on it; the pen injects onto that monitor. The
   desktop is streamed to the tablet as MJPEG (JPEG frames) on a second port.

## Multi-monitor

PenBridge is built for multi-monitor setups:

- **Receiver window**: drag it to any monitor; press **F11** to go fullscreen on
  the monitor it is currently on (Esc exits). Its position is remembered.
- **Graphics mode**: pick which monitor the pen targets.
- **Mirror mode**: pick which monitor is shared to the tablet.

Monitor choices are saved to `%APPDATA%\PenBridge\config.ini`.

## How to run

1. Download the latest `PenBridge-1.0.N.zip` from the
   [Releases](https://github.com/landrywandji1/penbridge-windows/releases) page
   and unzip it anywhere.
2. Run `PenBridge.exe`. The status window shows:
   - this PC's **LAN IPv4 address and port**,
   - a **6-digit pairing code** (new every launch),
   - a **QR code** encoding `penbridge://<ip>:7788?code=<code>`.
3. In the PenBridge Android app, scan the QR code (or type the IP + code).
4. Pick a mode on the tablet and start drawing.

The exe is self-contained (static runtime) — no Visual C++ redistributable
needed.

## Firewall

PenBridge listens **only on your LAN**:

- **TCP 7788** — control + pen/stroke data (tablet → PC).
- **TCP 7789** — mirror-mode video (PC → tablet), used only while mirroring.

On first launch Windows Firewall may prompt to allow PenBridge on
**Private networks** — allow it. These ports are not exposed to the internet;
keep them restricted to Private networks.

## Pairing

A fresh 6-digit code is generated each launch and shown on screen (and in the
QR). The tablet must present the matching code in its `hello` message or the PC
rejects the connection. This keeps a stranger on the same Wi‑Fi from connecting.

**Reconnecting:** the PC keeps listening after a tablet disconnects. When the
tablet's connection drops (sleep, Wi‑Fi blip) it reconnects and re-sends `hello`
with the same code; the PC drops the stale connection, resets per-session state
(stops any mirror capture, returns to idle) and resumes. Only one tablet is
served at a time — a newly connecting tablet takes over from the previous one.

## Updates

**Help → Check for updates** (button on the status window) asks GitHub for
`releases/latest/download/version.json`. If a newer `versionCode` is published,
PenBridge offers to download the new zip, extract it, launch the new
`PenBridge.exe`, and exit. A silent check also runs a few seconds after launch.

## Build from source

Requires CMake ≥ 3.20 and Visual Studio 2022 (MSVC, C++17).

```bat
cmake -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release
```

The exe is at `build\Release\PenBridge.exe`. The version number is derived from
the git commit count (`1.0.<N>`). CI (GitHub Actions, `windows-latest`) builds
every push to `main` and publishes a Release with the zip and `version.json`.

## Wire protocol (PenBridge v1)

Plain TCP; this app is the **server**. Newline-delimited compact JSON, UTF‑8,
coordinates normalized `0.0..1.0`.

**Control channel — TCP 7788**

| Direction | Message |
|-----------|---------|
| A→PC | `{"t":"hello","code":"482917","device":"<model>","ver":"1.0.0"}` |
| PC→A | `{"t":"welcome","pc":"<computername>","ver":"1.0.0"}` or `{"t":"deny","reason":"bad_code"}` |
| A→PC | `{"t":"mode","mode":"home"}` \| `"whiteboard"` \| `"graphics"` \| `"mirror"` (any non-mirror value stops mirror capture) |
| A→PC | `{"t":"stroke_start","id":123,"tool":"pen","color":"#111111","page":0}` (tool: `pen`\|`marker`\|`highlighter`\|`eraser`) |
| A→PC | `{"t":"pts","id":123,"p":[[x,y,pressure],…]}` |
| A→PC | `{"t":"stroke_end","id":123}` |
| A→PC | `{"t":"clear","page":0}` · `{"t":"page","page":1}` · `{"t":"undo"}` |
| A→PC | `{"t":"laser","x":..,"y":..}` · `{"t":"laser_off"}` |
| A→PC | `{"t":"doc_open","name":"lecture.pdf","pages":12}` |
| A→PC | `{"t":"doc_page","page":0,"w":1240,"h":1754,"fmt":"jpeg","img":"<base64 jpeg>"}` |
| A→PC | `{"t":"doc_close"}` |
| A→PC | `{"t":"pen","phase":"hover\|down\|move\|up","x":0.5,"y":0.5,"pr":0.0,"tilt":0,"btn":0}` |
| A→PC | `{"t":"mirror_monitor","index":0}` |
| A→PC | `{"t":"ping","ts":<ms>}` → PC→A `{"t":"pong","ts":<ms>}` |

The `eraser` tool streams like any other stroke but, instead of drawing,
clears ink the eraser path passes over (ink only — never the page image). Redo
is just a fresh `stroke_start`/`pts`/`stroke_end` re-sent with the same id.

Stroke `pts` x,y are normalized within the **document page rect** (the
letterboxed image) in document mode, or within the board draw area on the blank
whiteboard. `pen` x,y are normalized to the target monitor's rect.

**Video channel — TCP 7789 (mirror mode, PC → tablet)**

Continuous frames while mirroring, each framed as:

```
[uint32 big-endian length][jpeg bytes]
```

Frames are capped at ~20 fps, unchanged frames are skipped, and `TCP_NODELAY`
is set. Capture uses GDI `StretchBlt` with `HALFTONE` filtering for crisp
downscaling.

**Quality / resolution** is selectable in the status window and persisted to
`config.ini`:

| Level | Resolution cap (long side) | JPEG quality |
|-------|---------------------------|--------------|
| High   | native, capped at 2560 px | ~0.85 |
| Medium | 1920 px                   | ~0.75 |
| Low    | 1280 px                   | ~0.60 |
| **Auto** (default) | adapts between the three levels | — |

**Auto** measures how long each frame's `send()` takes (one frame is captured,
encoded and fully sent before the next is grabbed — no unbounded queue) and uses
ping RTT as a secondary signal. If frames can't be sent within the ~20 fps budget
(or RTT climbs past ~180 ms) it steps down a level; after ~18 comfortable frames
it steps up, with a cooldown so it doesn't oscillate. The status window shows the
live level, e.g. "Auto (High)". Picking High/Medium/Low pins that level.

> **Future:** an H.264 / Media Foundation encoder would give full native
> resolution at a fraction of this bandwidth. This MJPEG path trades bandwidth
> for implementation simplicity.

## License / third-party

- [nlohmann/json](https://github.com/nlohmann/json) (MIT) — vendored single header.
- [Nayuki QR-Code-generator](https://github.com/nayuki/QR-Code-generator) (MIT) — vendored.

---
Built by HuPrin Systems.
