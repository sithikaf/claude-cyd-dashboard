// ESP32 CYD — PC stats dashboard.
//
// Reads JSON frames from Serial (115200 baud, one object per line) and renders
// a 320x240 landscape dashboard showing CPU, GPU, RAM, and the top 3 processes
// by CPU usage. Companion script: pc-agent/pc_stats.py on the host PC.
//
// Wire format (single line, newline-terminated):
//   {"cpu":23.4,"cpu_t":52,"ram_u":18.7,"ram_t":31.8,
//    "gpu":12,"vram_u":1.8,"vram_t":4.0,
//    "procs":[["chrome.exe",14.2],["code.exe",8.1],["explorer.exe",3.0]]}
//
// TFT_eSPI must be configured via its User_Setup.h — see User_Setup.h.cyd.

#include <TFT_eSPI.h>
#include <ArduinoJson.h>
#include <Preferences.h>
#include "mascot_sprites.h"

// FreeSansBold18pt7b is automatically pulled in by TFT_eSPI when LOAD_GFXFF is
// defined in User_Setup.h — no extra #include needed; just reference it.

TFT_eSPI tft = TFT_eSPI();
static Preferences prefs;


// --- Layout (landscape, 320x240) ---
static constexpr int SCREEN_W   = 320;
static constexpr int SCREEN_H   = 240;
static constexpr int HEADER_H   = 18;
static constexpr int TILE_TOP   = HEADER_H;
static constexpr int TILE_H     = 92;
static constexpr int TILE_W     = 160;
static constexpr int RAM_TOP    = TILE_TOP + TILE_H;   // 110
static constexpr int RAM_H      = 42;
static constexpr int PROC_TOP        = RAM_TOP + RAM_H;     // 152
static constexpr int PROC_H          = SCREEN_H - PROC_TOP; // 88
static constexpr int PROC_HEADER_H   = 16;
static constexpr int PROC_ROWS_TOP   = PROC_TOP + PROC_HEADER_H;
static constexpr int PROC_ROW_H      = 24;
static constexpr int COL_NAME_X      = 4;
static constexpr int COL_NAME_W      = 166;
static constexpr int COL_CPU_X       = 170;
static constexpr int COL_CPU_W       = 50;
static constexpr int COL_MEM_X       = 220;
static constexpr int COL_MEM_W       = 96;

// --- Themes (Carbon Mono dark + inverted light) ---
struct Theme {
  uint16_t bg, panel, border, label, value, accent, barBg, barFg, gpu, ram, heat;
};

static const Theme THEMES[2] = {
  // 0 = dark   bg#000 panel#000 border#404040 label#cccccc text#ffffff accent#cyan
  //           barBg#202020 barFg#cyan gpu#green ram#orange heat#vivid-blue
  { 0x0000, 0x0000, 0x4208, 0xCE79, 0xFFFF, 0x07FF, 0x2104, 0x07FF, 0x07E0, 0xFD20, 0x041F },
  // 1 = light bg#fff panel#fff border#bdbdbd label#555555 text#000 accent#teal
  //           barBg#dadada barFg#teal gpu#forest ram#brick heat#material-blue
  { 0xFFFF, 0xFFFF, 0xBDD7, 0x52AA, 0x0000, 0x0451, 0xDEDB, 0x0451, 0x0420, 0xB2C0, 0x1CDA },
};

static uint8_t themeIdx = 0;
#define T (THEMES[themeIdx])

// --- Mode state ---
enum Mode : uint8_t { MODE_STATS = 0, MODE_CLAUDE = 1 };
static Mode    currentMode      = MODE_STATS;
static bool    claudeActiveLast = false;

// --- Claude mode runtime state ---
static float    mascotX = 60, mascotY = 140;
static float    mascotVX = 1.4f, mascotVY = 1.1f;
static int      mascotLastX = -1, mascotLastY = -1;   // -1 = no previous draw
static uint8_t  poseIdx = 0;
static char     lastWord[24] = "";

// Sparkle animation (driven independently of JSON frames)
static uint8_t  sparkleFrame    = 0;
static uint32_t lastSparkleMs   = 0;
static int      sparkleAnchorX  = 0;
static int      sparkleAnchorY  = 0;
static int      sparkleOffX     = 0;
static int      sparkleOffY     = 0;
static bool     sparkleAnchorSet = false;

// --- Serial line buffer ---
static constexpr size_t SERIAL_LINE_MAX = 512;
static char     lineBuf[SERIAL_LINE_MAX];
static size_t   lineLen = 0;

static uint32_t lastFrameMs = 0;
static bool     splashShown = false;
static bool     chromeDrawn = false;
static char     lastSortKey = '\0';

// ---------- Drawing helpers ----------

static void drawBar(int x, int y, int w, int h, float pct, uint16_t fg) {
  if (pct < 0)   pct = 0;
  if (pct > 100) pct = 100;
  int filled = (int)((w - 2) * pct / 100.0f);
  tft.drawRect(x, y, w, h, T.border);
  tft.fillRect(x + 1, y + 1, filled, h - 2, fg);
  tft.fillRect(x + 1 + filled, y + 1, (w - 2) - filled, h - 2, T.barBg);
}

// Lerp two RGB565 colors. t in [0, 1]. Used for heatmap cell tinting.
static uint16_t lerp565(uint16_t a, uint16_t b, float t) {
  if (t < 0) t = 0; if (t > 1) t = 1;
  uint8_t ar = (a >> 11) & 0x1F, ag = (a >> 5) & 0x3F, ab = a & 0x1F;
  uint8_t br = (b >> 11) & 0x1F, bg = (b >> 5) & 0x3F, bb = b & 0x1F;
  uint8_t r = ar + (uint8_t)((int)(br - ar) * t);
  uint8_t g = ag + (uint8_t)((int)(bg - ag) * t);
  uint8_t bl = ab + (uint8_t)((int)(bb - ab) * t);
  return (uint16_t)((r << 11) | (g << 5) | bl);
}

// Right-pad a value region with the panel background before drawing new text.
static void drawValue(int x, int y, int w, int h, const String& s,
                      uint8_t font, uint16_t fg) {
  tft.fillRect(x, y, w, h, T.panel);
  tft.setTextColor(fg, T.panel);
  tft.setTextDatum(TL_DATUM);
  tft.drawString(s, x, y, font);
}

static void drawChrome() {
  tft.fillScreen(T.bg);

  // Header
  tft.fillRect(0, 0, SCREEN_W, HEADER_H, T.panel);
  tft.setTextColor(T.accent, T.panel);
  tft.setTextDatum(TL_DATUM);
  tft.drawString("PC STATS", 6, 2, 2);
  tft.setTextColor(T.label, T.panel);
  tft.setTextDatum(TR_DATUM);
  tft.drawString("CYD dashboard", SCREEN_W - 6, 2, 2);

  // CPU tile (left)
  tft.fillRect(0, TILE_TOP, TILE_W, TILE_H, T.panel);
  tft.drawRect(0, TILE_TOP, TILE_W, TILE_H, T.border);
  tft.setTextColor(T.label, T.panel);
  tft.setTextDatum(TL_DATUM);
  tft.drawString("CPU", 8, TILE_TOP + 6, 2);

  // GPU tile (right)
  tft.fillRect(TILE_W, TILE_TOP, TILE_W, TILE_H, T.panel);
  tft.drawRect(TILE_W, TILE_TOP, TILE_W, TILE_H, T.border);
  tft.drawString("GPU", TILE_W + 8, TILE_TOP + 6, 2);

  // RAM tile (full width)
  tft.fillRect(0, RAM_TOP, SCREEN_W, RAM_H, T.panel);
  tft.drawRect(0, RAM_TOP, SCREEN_W, RAM_H, T.border);
  tft.drawString("RAM", 8, RAM_TOP + 4, 2);

  // Process list (static frame only — renderProcs paints the header + rows)
  tft.fillRect(0, PROC_TOP, SCREEN_W, PROC_H, T.panel);
  tft.drawRect(0, PROC_TOP, SCREEN_W, PROC_H, T.border);

  chromeDrawn = true;
}

static void drawSplash(const char* msg) {
  tft.fillScreen(T.bg);
  tft.setTextColor(T.accent, T.bg);
  tft.setTextDatum(MC_DATUM);
  tft.drawString("PC STATS", SCREEN_W / 2, SCREEN_H / 2 - 20, 4);
  tft.setTextColor(T.label, T.bg);
  tft.drawString(msg, SCREEN_W / 2, SCREEN_H / 2 + 14, 2);
  splashShown = true;
  chromeDrawn = false;
}

// Repaint everything in the current theme. Called after theme/mode toggle.
// The next serial frame will repaint values/word on top of the cleared canvas.
static void forceFullRedraw() {
  chromeDrawn = false;
  splashShown = false;
  mascotLastX = mascotLastY = -1;                  // mascot will redraw from scratch
  lastSortKey = '\0';                              // force proc header repaint
  sparkleAnchorSet = false;                        // sparkle waits for renderClaude
  tft.fillScreen(T.bg);
  bool haveData = (lastFrameMs != 0) && (millis() - lastFrameMs <= 5000);
  if (currentMode == MODE_CLAUDE) {
    // renderClaude paints on the next serial frame; nothing to draw now.
  } else if (haveData) {
    drawChrome();
  } else {
    drawSplash("Waiting for PC...");
  }
}

static void toggleTheme() {
  themeIdx = (themeIdx + 1) % 2;
  prefs.putUChar("theme", themeIdx);
  forceFullRedraw();
}

static void toggleMode() {
  currentMode = (currentMode == MODE_STATS) ? MODE_CLAUDE : MODE_STATS;
  forceFullRedraw();
}

// ---------- Render fields from a parsed JSON document ----------

static String fmtPct(JsonVariant v) {
  if (v.isNull()) return String("--");
  return String(v.as<float>(), 0) + "%";
}

static String fmtTemp(JsonVariant v) {
  if (v.isNull()) return String("--");
  return String(v.as<float>(), 0) + "C";
}

static String fmtGB(JsonVariant v) {
  if (v.isNull()) return String("--");
  float f = v.as<float>();
  return String(f, f < 10 ? 2 : 1);
}

static void renderCpu(JsonDocument& doc) {
  float cpu = doc["cpu"] | 0.0f;
  // value row: big % on the left, temp on the right
  drawValue(8,  TILE_TOP + 24, 90, 28, fmtPct(doc["cpu"]),  4, T.value);
  drawValue(98, TILE_TOP + 30, 60, 20, fmtTemp(doc["cpu_t"]), 2, T.label);
  drawBar(8, TILE_TOP + 64, TILE_W - 16, 16, cpu, T.barFg);
}

static void renderGpu(JsonDocument& doc) {
  float gpu = doc["gpu"] | 0.0f;
  drawValue(TILE_W + 8,  TILE_TOP + 24, 90, 28, fmtPct(doc["gpu"]), 4, T.value);

  String vram;
  JsonVariant u = doc["vram_u"];
  JsonVariant t = doc["vram_t"];
  if (u.isNull() || t.isNull()) {
    vram = "-- / -- GB";
  } else {
    vram = fmtGB(u) + "/" + fmtGB(t) + " GB";
  }
  drawValue(TILE_W + 8, TILE_TOP + 56, TILE_W - 16, 16, vram, 2, T.label);
  drawBar(TILE_W + 8, TILE_TOP + 74, TILE_W - 16, 12, gpu, T.gpu);
}

static void renderRam(JsonDocument& doc) {
  JsonVariant u = doc["ram_u"];
  JsonVariant t = doc["ram_t"];
  float used  = u | 0.0f;
  float total = t | 1.0f;
  float pct   = total > 0 ? (used / total) * 100.0f : 0.0f;

  String line;
  if (u.isNull() || t.isNull()) {
    line = "-- / -- GB";
  } else {
    line = String(used, 1) + " / " + String(total, 1) + " GB  (" +
           String(pct, 0) + "%)";
  }
  drawValue(40, RAM_TOP + 4, SCREEN_W - 48, 16, line, 2, T.value);
  drawBar(8, RAM_TOP + 22, SCREEN_W - 16, 14, pct, T.ram);
}

static String fmtMem(float mb) {
  if (mb >= 1000.0f) return String(mb / 1024.0f, 1) + " GB";
  return String((int)(mb + 0.5f)) + " MB";
}

static void renderProcs(JsonDocument& doc) {
  JsonArray arr = doc["procs"].as<JsonArray>();
  const char* psort = doc["psort"] | "c";
  char sortKey = psort[0];
  bool sortChanged = (sortKey != lastSortKey);
  lastSortKey = sortKey;

  float ramTotalMB = (float)(doc["ram_t"] | 1.0f) * 1024.0f;
  if (ramTotalMB < 1.0f) ramTotalMB = 1.0f;

  // ----- Header row (repainted only when the sort key changes) -----
  if (sortChanged) {
    tft.fillRect(2, PROC_TOP + 2, SCREEN_W - 4, PROC_HEADER_H - 2, T.panel);
    tft.setTextDatum(TL_DATUM);
    tft.setTextColor(T.label, T.panel);
    tft.drawString(sortKey == 'm' ? "by Memory" : "by CPU",
                   COL_NAME_X, PROC_TOP + 2, 2);

    tft.setTextDatum(TC_DATUM);
    tft.setTextColor(sortKey == 'c' ? T.value : T.label, T.panel);
    tft.drawString("CPU", COL_CPU_X + COL_CPU_W / 2, PROC_TOP + 2, 2);
    tft.setTextColor(sortKey == 'm' ? T.value : T.label, T.panel);
    tft.drawString("MEM", COL_MEM_X + COL_MEM_W / 2, PROC_TOP + 2, 2);
  }

  // ----- Data rows (3 rows, heat-tinted CPU + MEM cells) -----
  int rowIdx = 0;
  for (JsonVariant item : arr) {
    if (rowIdx >= 3) break;

    const int y = PROC_ROWS_TOP + rowIdx * PROC_ROW_H;
    const char* name = item[0] | "?";
    float cpu    = item[1] | 0.0f;
    float mem_mb = item[2] | 0.0f;

    float cpuFrac = cpu / 100.0f;
    float memFrac = mem_mb / ramTotalMB;
    if (cpuFrac < 0) cpuFrac = 0; if (cpuFrac > 1) cpuFrac = 1;
    if (memFrac < 0) memFrac = 0; if (memFrac > 1) memFrac = 1;

    // Row background (clears any leftover text from the previous frame)
    tft.fillRect(1, y, SCREEN_W - 2, PROC_ROW_H, T.panel);

    // Heat-tinted cell backgrounds. Cap intensity well below full accent
    // so the value text stays readable. Memory gets a boost since per-proc
    // memory rarely exceeds ~25% of total RAM.
    uint16_t cpuTint = lerp565(T.panel, T.heat, cpuFrac * 0.55f);
    uint16_t memTint = lerp565(T.panel, T.heat, memFrac * 2.0f);
    tft.fillRect(COL_CPU_X, y + 1, COL_CPU_W, PROC_ROW_H - 2, cpuTint);
    tft.fillRect(COL_MEM_X, y + 1, COL_MEM_W, PROC_ROW_H - 2, memTint);

    // Name (truncate to fit)
    tft.setTextDatum(ML_DATUM);
    tft.setTextColor(T.value, T.panel);
    String n(name);
    while (n.length() > 0 && tft.textWidth(n, 2) > COL_NAME_W - 8) {
      n.remove(n.length() - 1);
    }
    tft.drawString(n, COL_NAME_X, y + PROC_ROW_H / 2, 2);

    // CPU%
    tft.setTextDatum(MC_DATUM);
    tft.setTextColor(T.value, cpuTint);
    tft.drawString(String(cpu, 1) + "%",
                   COL_CPU_X + COL_CPU_W / 2, y + PROC_ROW_H / 2, 2);

    // MEM
    tft.setTextColor(T.value, memTint);
    tft.drawString(fmtMem(mem_mb),
                   COL_MEM_X + COL_MEM_W / 2, y + PROC_ROW_H / 2, 2);

    rowIdx++;
  }
}

// ---------- Claude mode rendering ----------

// Six sparkle frames matching Claude Code's spinner: · ✢ ✳ ∗ ✻ ✽.
// Each frame is hand-built from drawLine/fillCircle since TFT_eSPI's default
// fonts don't include these glyphs. Bounding box is ~21x21 (cx-10..cx+10).
static void drawSparkleFrame(int cx, int cy, uint8_t frame, uint16_t color) {
  switch (frame % 6) {
    case 0: {                                            // · middle dot
      tft.fillCircle(cx, cy, 1, color);
      break;
    }
    case 1: {                                            // ✢ four balloon-spoked
      const int r = 5;
      tft.drawLine(cx - r, cy, cx + r, cy, color);
      tft.drawLine(cx, cy - r, cx, cy + r, color);
      tft.fillCircle(cx + r, cy, 1, color);
      tft.fillCircle(cx - r, cy, 1, color);
      tft.fillCircle(cx, cy - r, 1, color);
      tft.fillCircle(cx, cy + r, 1, color);
      tft.fillCircle(cx, cy, 1, color);
      break;
    }
    case 2: {                                            // ✳ eight-spoked
      const int r = 6, d = 4;                            // d ≈ r * cos(45°)
      tft.drawLine(cx - r, cy, cx + r, cy, color);
      tft.drawLine(cx, cy - r, cx, cy + r, color);
      tft.drawLine(cx - d, cy - d, cx + d, cy + d, color);
      tft.drawLine(cx - d, cy + d, cx + d, cy - d, color);
      tft.fillCircle(cx, cy, 2, color);
      break;
    }
    case 3: {                                            // ∗ six-spoked small
      const int r = 5, dx = 3, dy = 4;                   // ≈ r/2, r*√3/2
      tft.drawLine(cx - r, cy, cx + r, cy, color);
      tft.drawLine(cx - dx, cy - dy, cx + dx, cy + dy, color);
      tft.drawLine(cx - dx, cy + dy, cx + dx, cy - dy, color);
      tft.fillCircle(cx, cy, 1, color);
      break;
    }
    case 4: {                                            // ✻ teardrop-spoked
      const int r = 7, dx = 4, dy = 6;
      tft.drawLine(cx - r, cy, cx + r, cy, color);
      tft.drawLine(cx - dx, cy - dy, cx + dx, cy + dy, color);
      tft.drawLine(cx - dx, cy + dy, cx + dx, cy - dy, color);
      tft.fillCircle(cx, cy, 2, color);
      // Teardrop tips
      tft.fillCircle(cx + r, cy, 1, color);
      tft.fillCircle(cx - r, cy, 1, color);
      tft.fillCircle(cx + dx, cy + dy, 1, color);
      tft.fillCircle(cx - dx, cy + dy, 1, color);
      tft.fillCircle(cx + dx, cy - dy, 1, color);
      tft.fillCircle(cx - dx, cy - dy, 1, color);
      break;
    }
    case 5: {                                            // ✽ heavy teardrop
      const int r = 8, dx = 4, dy = 7;
      // Thick spokes — three parallel lines each
      for (int k = -1; k <= 1; k++) {
        tft.drawLine(cx - r, cy + k, cx + r, cy + k, color);
      }
      tft.drawLine(cx - dx, cy - dy, cx + dx, cy + dy, color);
      tft.drawLine(cx - dx - 1, cy - dy, cx + dx - 1, cy + dy, color);
      tft.drawLine(cx - dx + 1, cy - dy, cx + dx + 1, cy + dy, color);
      tft.drawLine(cx - dx, cy + dy, cx + dx, cy - dy, color);
      tft.drawLine(cx - dx - 1, cy + dy, cx + dx - 1, cy - dy, color);
      tft.drawLine(cx - dx + 1, cy + dy, cx + dx + 1, cy - dy, color);
      tft.fillCircle(cx, cy, 3, color);
      break;
    }
  }
}

// Pseudo-random in [-range, +range], cheap and good enough for jitter.
static int sparkleJitter(int range) {
  return (int)(esp_random() % (2 * range + 1)) - range;
}

// Erase the sparkle's previous footprint, advance the animation,
// optionally hop to a new offset position, and redraw.
static void pumpSparkle() {
  if (currentMode != MODE_CLAUDE) return;
  if (!sparkleAnchorSet) return;
  if (lastFrameMs == 0 || (millis() - lastFrameMs) > 5000) return;

  const uint32_t now = millis();
  if (now - lastSparkleMs < 100) return;
  lastSparkleMs = now;

  // 1. Erase old footprint (21x21 around old position)
  const int oldX = sparkleAnchorX + sparkleOffX;
  const int oldY = sparkleAnchorY + sparkleOffY;
  tft.fillRect(oldX - 10, oldY - 10, 21, 21, T.bg);

  // 2. Advance frame; every full cycle, hop to a new position
  sparkleFrame = (sparkleFrame + 1) % 6;
  if (sparkleFrame == 0) {
    sparkleOffX = sparkleJitter(3);
    sparkleOffY = sparkleJitter(2);
  }

  // 3. Draw new frame
  drawSparkleFrame(sparkleAnchorX + sparkleOffX,
                   sparkleAnchorY + sparkleOffY,
                   sparkleFrame, T.accent);
}

// Word band — sized for FreeSansBold 18pt (~24 px cap height).
static constexpr int WORD_Y      = 92;
static constexpr int WORD_H      = 44;
static constexpr int SPARKLE_R   = 7;
static constexpr int WORD_GAP    = 10;

static void renderClaude(JsonDocument& doc) {
  // 1. Pick word (fallback if claude inactive but mode forced)
  const char* w = doc["claude"]["word"] | "";
  if (!w || !*w) w = "Standing by";

  // 2. Track word changes (kept around for future use — e.g. fading transitions)
  if (strncmp(w, lastWord, sizeof(lastWord) - 1) != 0) {
    strncpy(lastWord, w, sizeof(lastWord) - 1);
    lastWord[sizeof(lastWord) - 1] = '\0';
  }

  // 3. Word composition: ✶  <word>...   centered horizontally.
  tft.setFreeFont(&FreeSansBold18pt7b);   // ~24 px cap height
  const int wordW = tft.textWidth(w);
  const int dotsW = tft.textWidth("...");
  const int totalW = (SPARKLE_R * 2) + WORD_GAP + wordW + 2 + dotsW;
  const int startX = (SCREEN_W - totalW) / 2;

  // Clear word band
  tft.fillRect(0, WORD_Y, SCREEN_W, WORD_H, T.bg);

  // 4. Anchor for the animated sparkle — pumpSparkle uses these.
  sparkleAnchorX  = startX + SPARKLE_R;
  sparkleAnchorY  = WORD_Y + WORD_H / 2;
  sparkleAnchorSet = true;
  drawSparkleFrame(sparkleAnchorX + sparkleOffX,
                   sparkleAnchorY + sparkleOffY,
                   sparkleFrame, T.accent);

  // 5. Draw word + ellipsis (middle-left datum so y is the vertical center).
  tft.setTextColor(T.value, T.bg);
  tft.setTextDatum(ML_DATUM);
  const int wy = WORD_Y + WORD_H / 2;
  tft.drawString(w,   startX + SPARKLE_R * 2 + WORD_GAP, wy);
  tft.drawString("...", startX + SPARKLE_R * 2 + WORD_GAP + wordW + 2, wy);
  tft.setFreeFont(NULL);                  // restore built-in font for other renderers
}

// ---------- Serial input + dispatch ----------

static void handleLine(char* line) {
  JsonDocument doc;
  DeserializationError err = deserializeJson(doc, line);
  if (err) {
    Serial.print("[json] err: ");
    Serial.println(err.c_str());
    return;
  }

  // Edge-triggered auto-switch on claude.active transitions.
  bool claudeActive = doc["claude"]["active"] | false;
  if (claudeActive != claudeActiveLast) {
    claudeActiveLast = claudeActive;
    Mode wanted = claudeActive ? MODE_CLAUDE : MODE_STATS;
    if (wanted != currentMode) {
      currentMode = wanted;
      forceFullRedraw();
    }
  }

  if (currentMode == MODE_STATS) {
    if (!chromeDrawn) drawChrome();
    renderCpu(doc);
    renderGpu(doc);
    renderRam(doc);
    renderProcs(doc);
  } else {
    renderClaude(doc);
  }

  lastFrameMs = millis();
}

// BOOT button (GPIO 0) — 40ms debounce, distinguishes:
//   short tap  -> toggleTheme()
//   long hold (>=700ms) -> toggleMode() (fires while still held)
static constexpr uint32_t BTN_DEBOUNCE_MS = 40;
static constexpr uint32_t BTN_LONG_MS     = 700;

static void pumpButton() {
  static int      last = HIGH;
  static uint32_t since = 0;
  static uint32_t pressedAt = 0;
  static bool     longFired = false;

  const int      state = digitalRead(0);
  const uint32_t now   = millis();

  if (state != last) {
    last  = state;
    since = now;
  }
  if (now - since <= BTN_DEBOUNCE_MS) return;        // still bouncing

  if (state == LOW) {                                // currently pressed
    if (pressedAt == 0) pressedAt = now;
    if (!longFired && (now - pressedAt) >= BTN_LONG_MS) {
      longFired = true;
      toggleMode();
    }
  } else {                                           // released
    if (pressedAt != 0 && !longFired) {
      toggleTheme();
    }
    pressedAt = 0;
    longFired = false;
  }
}

static void pumpSerial() {
  while (Serial.available()) {
    int c = Serial.read();
    if (c < 0) break;
    if (c == '\r') continue;
    if (c == '\n') {
      lineBuf[lineLen] = '\0';
      if (lineLen > 0) handleLine(lineBuf);
      lineLen = 0;
      continue;
    }
    if (lineLen < SERIAL_LINE_MAX - 1) {
      lineBuf[lineLen++] = (char)c;
    } else {
      // overflow: reset and resync at next newline
      lineLen = 0;
    }
  }
}

// ---------- Arduino entry points ----------

void setup() {
  Serial.setRxBufferSize(1024);
  Serial.begin(115200);
  tft.init();
  tft.setRotation(3);  // landscape, 180-rotated (USB on right)

  pinMode(0, INPUT_PULLUP);                 // BOOT button — theme toggle
  prefs.begin("cyd_stats", false);
  themeIdx = prefs.getUChar("theme", 0);    // 0 = dark, 1 = light

  drawSplash("Waiting for PC...");
}

void loop() {
  pumpButton();
  pumpSerial();
  pumpSparkle();

  // If no valid frame in 5s, fall back to splash.
  uint32_t now = millis();
  if (lastFrameMs == 0 || (now - lastFrameMs) > 5000) {
    if (!splashShown) drawSplash("Waiting for PC...");
  }

  delay(5);
}
