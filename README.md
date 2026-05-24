# ESP32 CYD — PC Stats Dashboard + Claude Code Mode

A live PC dashboard on a 2.8" ESP32 "Cheap Yellow Display", with a second mode
that turns into Claude Code's thinking-words spinner whenever Claude Code is
running on the host.

## What it does

- Live **CPU / GPU / RAM / Top-3 processes** on the TFT, updated every second.
- Process list looks like Task Manager — three columns (Name · CPU · Memory)
  with **heatmap-tinted cells** whose intensity tracks the value.
- Sort column **auto-cycles between CPU and Memory** every 10 seconds.
- **Claude Code mode**: when `claude` is detected in your process list, the
  screen automatically switches to a centered thinking word + an animated
  sparkle that cycles through `· ✢ ✳ ∗ ✻ ✽`, just like in your terminal.
- **Theme toggle** — short-press BOOT button flips between dark and light
  Carbon themes. Choice is saved to flash.
- **Mode toggle** — long-press BOOT (700 ms) flips between stats and Claude
  mode manually, overriding the auto-switch until Claude's state changes again.
- **Runs hidden at Windows logon** as a Scheduled Task; auto-reconnects when
  you unplug/replug the board.

## At a glance

```
PC (Python agent) ──► USB serial (auto-detect, 115200, JSON/line) ──► ESP32 CYD ──► 2.8" TFT
                                                                                       │
                                          ┌─ Stats mode ─────────────────────┐         │
                                          │  CPU% + temp │ GPU% + VRAM        │         │
                                          │       RAM used / total + bar     │         │
                                          │  Name      CPU     Memory        │  ←──────┘
                                          │  brave     0.4%  ▓▓ 1.9 GB       │
                                          │  code      0.0%  ▓▓ 1.1 GB       │
                                          └──────────────────────────────────┘
                                          ┌─ Claude mode ────────────────────┐
                                          │                                  │
                                          │           ✻  Pondering...        │
                                          │                                  │
                                          └──────────────────────────────────┘
```

*(photo of the working screen goes here)*

## Hardware

- **ESP32-2432S028R "Cheap Yellow Display" (CYD)** — ESP32-WROOM-32, 2.8"
  240×320 ILI9341 TFT, CH340 USB-serial (VID `1A86` / PID `7523`).
  - The exact board used here: [AliExpress listing](https://www.aliexpress.com/item/1005012179357958.html).
- Any USB-A to micro-USB cable that carries data (not just power).
- The screen is rotated 180° in firmware (`setRotation(3)`) — the USB cable
  exits on the **right** of the screen when oriented correctly.

## Quickstart

Assumes Windows (PowerShell), Arduino IDE installed, and a CYD plugged in.

```powershell
# 0. Clone and enter the repo
git clone https://github.com/sithikaf/claude-cyd-dashboard.git
cd claude-cyd-dashboard

# 1. Confirm the board (optional sanity check)
pip install esptool
python -m esptool --port COM3 chip_id    # use whatever COM the device shows up on

# 2. Install Arduino libraries (GUI step in Arduino IDE):
#    Tools -> Manage Libraries -> install "TFT_eSPI" (Bodmer) and "ArduinoJson" (v7)

# 3. Copy CYD-specific TFT_eSPI config into the library folder
#    (If your sketchbook lives elsewhere — e.g. redirected by OneDrive — check
#     Arduino IDE > File > Preferences > "Sketchbook location" and adjust.)
Copy-Item `
  ".\firmware\esp_pc_stats\User_Setup.h.cyd" `
  "$env:USERPROFILE\Documents\Arduino\libraries\TFT_eSPI\User_Setup.h" `
  -Force

# 4. In Arduino IDE: open firmware/esp_pc_stats/esp_pc_stats.ino,
#    Tools -> Board -> ESP32 Dev Module, pick the right port, Upload.

# 5. Set up the Python agent
cd pc-agent
python -m venv .venv
.\.venv\Scripts\Activate.ps1
pip install -r requirements.txt

# 6. Register the autostart Scheduled Task
.\install_autostart.ps1
Start-ScheduledTask -TaskName "ESP32 CYD PC Stats"
```

That's it. The board should switch from "Waiting for PC…" to a live dashboard
within a second.

---

## Repo layout

```
firmware/esp_pc_stats/
  esp_pc_stats.ino       Arduino sketch (everything: stats, claude mode, button, themes)
  User_Setup.h.cyd       Reference TFT_eSPI config to copy into the library folder
  mascot_sprites.h       Placeholder sprite header (currently unused — see "Customising")

pc-agent/
  pc_stats.py            Main loop: collect stats → JSON → serial. Default port: auto-detect.
  claude_words.py        ~170 thinking words shown in Claude mode
  requirements.txt       psutil, pyserial, nvidia-ml-py, wmi
  run.ps1                Manual launcher (mostly for debugging now)
  install_autostart.ps1  Registers a hidden Scheduled Task that runs at every logon
  uninstall_autostart.ps1 Removes the Scheduled Task

tools/
  sprites_to_c.py        One-shot converter: mascot PNG → C header. Currently unused.

assets/                  Place for the mascot sheet PNG when re-enabling that path
```

## First-time setup, in detail

### 1. Arduino IDE — board + libraries

1. **File → Preferences → Additional boards manager URLs**, paste:
   `https://raw.githubusercontent.com/espressif/arduino-esp32/gh-pages/package_esp32_index.json`
2. **Tools → Board → Boards Manager** → install **"esp32 by Espressif Systems"**
   (~200 MB, a few minutes).
3. **Tools → Manage Libraries** (Ctrl+Shift+I):
   - **TFT_eSPI** by Bodmer
   - **ArduinoJson** by Benoît Blanchon (v7.x)

### 2. Configure TFT_eSPI

TFT_eSPI is configured by editing a file *inside the library folder*, not by
including from the sketch. Find your sketchbook path in **Arduino IDE → File
→ Preferences → "Sketchbook location"** (default is
`%USERPROFILE%\Documents\Arduino`, but OneDrive often redirects it). Then:

```powershell
# Run from the repo root. Adjust the destination if your sketchbook is elsewhere.
Copy-Item `
  ".\firmware\esp_pc_stats\User_Setup.h.cyd" `
  "$env:USERPROFILE\Documents\Arduino\libraries\TFT_eSPI\User_Setup.h" `
  -Force
```

If you ever reinstall TFT_eSPI from Library Manager, **repeat this step** —
Library Manager will restore the stock `User_Setup.h`.

### 3. Flash the firmware

In Arduino IDE:
- **Tools → Board** → ESP32 Dev Module
- **Tools → Port** → current COM (Device Manager → Ports lists CH340)
- **Tools → Upload Speed** → 921600
- Open `firmware/esp_pc_stats/esp_pc_stats.ino`, hit Upload.

After upload the screen shows `PC STATS — Waiting for PC...`.

### 4. (Optional) CPU temperature

Windows doesn't expose CPU temps without help. To populate the `°C` field:

1. Install [LibreHardwareMonitor](https://github.com/LibreHardwareMonitor/LibreHardwareMonitor/releases).
2. Run it **as administrator**.
3. **Options → WMI Provider** → enable.

Without LHM the dashboard shows `--` for temperature; everything else is fine.

### 5. Python agent

```powershell
cd pc-agent
python -m venv .venv
.\.venv\Scripts\Activate.ps1
pip install -r requirements.txt
```

Test it manually before installing the autostart:

```powershell
python pc_stats.py          # uses --port auto by default
```

You should see `[serial] opened COM17 @ 115200` and the screen comes alive.
`Ctrl+C` to stop.

## Daily use / interactions

| Action | Effect |
|---|---|
| **Short-press BOOT** (<700 ms) | Toggle dark ↔ light theme. Choice saved to flash. |
| **Long-press BOOT** (≥700 ms) | Toggle Stats ↔ Claude mode manually. Override holds until Claude's running state changes. |
| **RST button** | Hard-reset the board. Comes back in the last-saved theme + auto mode. |
| Start `claude` in any terminal | Screen auto-switches to Claude mode within 1–2 s. |
| Quit `claude` (Ctrl+D, exit) | Screen auto-switches back to Stats mode within 1–2 s. |
| Wait 10 s in Stats mode | Sort column flips (CPU ↔ Memory). Active column has a brighter header. |
| Unplug/replug the board | Agent prints `reconnecting…` and rejoins. No crash. |

**Don't hold BOOT while powering on.** GPIO 0 low at reset puts the ESP32
into download mode, and the firmware never starts. A normal post-boot press
is fine.

## Run at logon (Scheduled Task)

Once-only:

```powershell
cd pc-agent
.\install_autostart.ps1
```

This registers a Scheduled Task named **"ESP32 CYD PC Stats"** that:
- Starts 15 s after every logon (gives USB time to enumerate).
- Runs `pythonw.exe` from the venv → no console window, no taskbar icon.
- Auto-restarts up to 999 times on crash (1 min apart).
- Allowed to run on battery.

Day-to-day commands:

```powershell
Start-ScheduledTask -TaskName "ESP32 CYD PC Stats"
Stop-ScheduledTask  -TaskName "ESP32 CYD PC Stats"
Get-ScheduledTaskInfo -TaskName "ESP32 CYD PC Stats"   # LastTaskResult 267009 = running
Get-Process pythonw                                     # should show one of your sessions

.\uninstall_autostart.ps1                               # nuke the task
```

To debug a misbehaving task: stop it, then run `python pc_stats.py` directly
so you can see any traceback.

## Wire protocol

One JSON object per line, newline-terminated, ASCII. Any field except
`procs`, `psort`, and `claude` may be `null` when its data source is
unavailable; the firmware shows `--` in that case.

```json
{
  "cpu": 23.4,
  "cpu_t": 52,
  "ram_u": 18.7,
  "ram_t": 31.8,
  "gpu": 12.0,
  "vram_u": 1.83,
  "vram_t": 4.00,
  "procs": [
    ["Brave Browser", 0.4, 1983],
    ["Code",          0.0, 1116],
    ["Claude",        0.0, 447]
  ],
  "psort": "m",
  "claude": { "active": true, "word": "Pondering" }
}
```

| Field | Meaning |
|---|---|
| `cpu` | Overall CPU utilization, percent. |
| `cpu_t` | CPU package temperature, °C. `null` if LibreHardwareMonitor isn't running. |
| `ram_u` / `ram_t` | RAM used / total, GB. |
| `gpu` | NVIDIA GPU utilization, percent. |
| `vram_u` / `vram_t` | VRAM used / total, GB. |
| `procs` | Top-3 processes as `[name, cpu_percent, memory_mb]`. Name truncated to 20 chars. |
| `psort` | Sort key for `procs`: `"c"` = CPU, `"m"` = memory. Cycles every 10 ticks. |
| `claude.active` | True iff a Claude Code / Claude desktop process is running. |
| `claude.word` | One of the 170 rotating "thinking" words; empty string when inactive. Changes every 3 ticks. |

The firmware's RX buffer is bumped to 1024 bytes in `setup()` to comfortably
fit the larger frames.

## Architecture

```
┌─────────────────────────────┐         ┌──────────────────────────────┐
│ pc-agent/pc_stats.py        │  USB    │ firmware/esp_pc_stats/.ino   │
│                             │ serial  │                              │
│  • psutil  (CPU/RAM/procs)  │ ──────► │  • parse JSON                │
│  • pynvml  (GPU/VRAM)       │  1 Hz   │  • mode state (Stats/Claude) │
│  • WMI     (CPU temp)       │ JSONL   │  • button (short/long-press) │
│  • claude_active() scan     │         │  • theme persistence (NVS)   │
│  • word + sort cycling      │         │  • renderers (CPU/GPU/RAM/   │
│  • auto-port-find by VID/PID│         │     procs/claude)            │
└─────────────────────────────┘         │  • 10 Hz sparkle pump        │
                                        └──────────────────────────────┘
```

**Why serial, not Wi-Fi:** the board is plugged into the PC anyway. Serial
is one-hop, no auth, no DHCP, no flaky reconnects.

**Why all the rendering on the ESP32:** keeps the PC agent pure data — the
agent never knows what mode the screen is in. To change the look, only the
firmware moves.

**Persistence:** theme index is the only state saved to flash (NVS via the
`Preferences` library). Mode is not persisted — it follows Claude's process
state on every boot.

## Troubleshooting

| Symptom | Fix |
|---|---|
| Screen upside down | `setRotation(3)` is for cable-on-right. If your board mounts the other way, change to `setRotation(1)` in `setup()` and re-flash. |
| White or scrambled screen after flash | You have the ST7789 variant of CYD. Edit `User_Setup.h` in the TFT_eSPI library folder: comment `ILI9341_2_DRIVER`, uncomment `ST7789_DRIVER`. Re-flash. |
| Colors look swapped (red↔blue) | Uncomment `#define TFT_RGB_ORDER TFT_BGR` in `User_Setup.h`. Re-flash. |
| Compile error: `expected unqualified-id before numeric constant` near `LINE_MAX` | Already fixed in this codebase — `SERIAL_LINE_MAX` is used. If you copy-paste old code in, rename the constant; `LINE_MAX` is a POSIX macro from `<limits.h>`. |
| Compile error: `redefinition of 'const uint8_t FreeSansBold18pt7bBitmaps[]'` | Don't `#include <Fonts/GFXFF/FreeSansBold18pt7b.h>` — TFT_eSPI auto-includes all Free fonts when `LOAD_GFXFF` is on, so re-including duplicates them. Just reference the symbol directly: `tft.setFreeFont(&FreeSansBold18pt7b);`. |
| Compile error: `Free_Fonts.h: No such file` | `Free_Fonts.h` is a TFT_eSPI examples helper, not on the include path. Don't use it — reference font structs directly (`&FreeSansBold18pt7b` etc). |
| `Could not find a part of the path … Arduino\libraries\TFT_eSPI` | You haven't installed TFT_eSPI yet via Library Manager. Install it, then re-run the `Copy-Item` from "Configure TFT_eSPI". |
| `COMxx access denied` (Python) | Arduino IDE's Serial Monitor (or PuTTY, another script) holds the port exclusively. Close it. Same applies in reverse before flashing. |
| `No module named pyserial`, `psutil`, etc. | Venv not activated. `cd pc-agent ; .\.venv\Scripts\Activate.ps1` first. |
| GPU/VRAM fields stay `--` | `pynvml` failed; the agent falls back to a `nvidia-smi` subprocess. If neither is available (no NVIDIA GPU), this is expected. |
| Claude mode never auto-triggers | The agent looks for `claude-code` (the npm package name) in any process name or cmdline. Verify with `Get-CimInstance Win32_Process \| Where-Object { $_.CommandLine -match 'claude-code' } \| Select Name, CommandLine`. |
| Stuck in Claude mode when no `claude` is running | An older too-loose match included anything with "claude" in its name (Anthropic desktop app, VS Code extensions, etc.). The detector now requires `claude-code` specifically — the npm package name of the CLI. If you somehow still see false positives, the command above will show what matched. |
| Screen stays on splash even with agent running | Arduino IDE Serial Monitor is open. Or the task ran before USB enumerated — restart the Scheduled Task. |
| Scheduled Task starts but nothing happens | `Stop-ScheduledTask` it and run `python pc_stats.py` in PowerShell directly so you can see the traceback. |

## Customising

- **Theme colours** — `THEMES[]` at the top of `esp_pc_stats.ino`. Two entries
  (dark + light); add a third and update `themeIdx = (themeIdx + 1) % N` to
  rotate through more. Each entry is 11 RGB565 values.
- **Sparkle frames** — `drawSparkleFrame()` defines six shapes case-by-case.
  Edit the geometry or add cases; `pumpSparkle()` cycles `frame % 6` so bump
  that modulo if you add more.
- **Claude word font** — currently `FreeSansBold18pt7b` (~24 px caps), set via
  `tft.setFreeFont(&FreeSansBold18pt7b)` in `renderClaude()`. The font symbol
  is pulled in automatically because `LOAD_GFXFF` is defined in
  `User_Setup.h` — no `#include` for the font file is needed (including it
  causes a duplicate-symbol error). Swap for any other GFX free font symbol
  (e.g. `FreeMonoBold18pt7b`, `FreeSans24pt7b`) — they're all in scope when
  `LOAD_GFXFF` is on. Adjust `WORD_Y` / `WORD_H` if you change the cap height.
- **Word list** — edit `pc-agent/claude_words.py`. The list is sent verbatim;
  any string under ~24 chars is fine.
- **Word cadence** — `_word_state` in `pc_stats.py`; currently changes every
  3 ticks. Sort cadence is in `_sort_state`, currently every 10 ticks.
- **Mascot, if you want to revisit it** — the scaffolding is still in place:
  - `tools/sprites_to_c.py` converts an `assets/mascot_sheet.png` to
    `firmware/esp_pc_stats/mascot_sprites.h` (48×48 sprites, auto bg detect).
  - The firmware currently doesn't push the images — re-enable the mascot
    section inside `renderClaude()` (it was removed when the placeholder
    looked bad). State variables `mascotX/Y/VX/VY`, `poseIdx`, etc. are
    still declared.

## Out of scope / future ideas

- Real "Claude is actively thinking" detection (tailing the JSONL transcript)
  rather than "process exists".
- Touchscreen input — the XPT2046 controller is wired but the driver isn't
  included in the build.
- Backlight dim / off via GPIO 21 when idle; pairs nicely with the LDR.
- Wi-Fi transport (so the screen doesn't need to be tethered).
- A second status row showing network / disk IO.
- Custom Claude mascot, properly.
