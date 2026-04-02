
#include <Arduino.h>
#include <vector>
#include <memory>
#include <algorithm>
#include <math.h>

// ---- M5GFX (CVBS) -------------------------------------------------------
#include <M5UnitRCA.h>
// #include <M5Core2.h>
#include <M5GFX.h> // M5Canvas

// ---- ESP-IDF new I2S driver (Standard) ----------------------------------
extern "C"
{
#include "driver/i2s_std.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
}

// ========================================================================
//  Utility
// ========================================================================
namespace Color565
{
  inline uint16_t rgb(uint8_t r, uint8_t g, uint8_t b)
  {
    return ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3);
  }
}
void audioTaskEntry(void *pv);
// ========================================================================
//  BPM / Cue bus
// ========================================================================
struct Cue
{
  float beat;    // trigger beat
  int id;        // event id
  float a, b, c; // params
};

struct Events
{
  std::vector<Cue> fired;
};

struct BeatClock
{
  float bpm;
  float offsetSec;
  float beatsPerBar;
  uint32_t startMs;

  BeatClock() : bpm(120.0f), offsetSec(0.0f), beatsPerBar(4.0f), startMs(0) {}
  BeatClock(float bpm_, float off_, float bpb_, uint32_t nowMs)
      : bpm(bpm_), offsetSec(off_), beatsPerBar(bpb_), startMs(nowMs) {}

  float beat(uint32_t nowMs) const
  {
    float t = 0.001f * (float)(nowMs - startMs) - offsetSec;
    if (t < 0.0f)
      return 0.0f;
    return t * (bpm / 60.0f);
  }
};

class CueBus
{
public:
  CueBus() : loop(false), loopBeats(0.0f), cursor(0), lastBeat(0.0f) {}
  CueBus(const std::vector<Cue> &list, bool loop_, float loopBeats_)
      : cues(list), loop(loop_), loopBeats(loopBeats_), cursor(0), lastBeat(0.0f) {}

  void reset(float currentBeat)
  {
    cursor = 0;
    lastBeat = currentBeat;
  }

  Events consume(float currentBeat)
  {
    Events ev;
    if (cues.empty())
    {
      lastBeat = currentBeat;
      return ev;
    }

    float from = lastBeat;
    float to = currentBeat;

    if (loop && to >= loopBeats)
    {
      collect(ev, from, loopBeats);
      collect(ev, 0.0f, fmodf(to, loopBeats));
      cursor = 0;
      lastBeat = fmodf(to, loopBeats);
      return ev;
    }

    collect(ev, from, to);
    lastBeat = to;
    return ev;
  }

private:
  std::vector<Cue> cues;
  bool loop;
  float loopBeats;
  size_t cursor;
  float lastBeat;

  void collect(Events &ev, float from, float to)
  {
    if (from > to)
      std::swap(from, to);
    while (cursor < cues.size() && cues[cursor].beat <= to + 1e-6f)
    {
      if (cues[cursor].beat > from + 1e-6f)
      {
        ev.fired.push_back(cues[cursor]);
      }
      cursor++;
    }
  }
};

// ========================================================================
//  Scene framework
// ========================================================================
struct AppContext
{
  M5Canvas &canvas; // off-screen target
  int width;
  int height;
  float time;
  float beat;
};

struct Scene
{
  virtual ~Scene() {}
  virtual const char *name() const = 0;
  virtual void init(AppContext &) = 0;
  virtual void onEnter(AppContext &) {}
  virtual void onExit(AppContext &) {}
  virtual void update(AppContext &, float dt, const Events &) = 0;
  virtual void render(AppContext &) = 0;
};

class SceneManager
{
public:
  SceneManager() : currentIndex(0) {}

  void add(std::unique_ptr<Scene> scene)
  {
    scenes.emplace_back(std::move(scene));
  }

  void initAll(AppContext &ctx)
  {
    for (auto &s : scenes)
      s->init(ctx);
    if (!scenes.empty())
      scenes[currentIndex]->onEnter(ctx);
  }

  void next(AppContext &ctx)
  {
    if (scenes.size() < 2)
      return;
    scenes[currentIndex]->onExit(ctx);
    currentIndex = (currentIndex + 1) % scenes.size();
    scenes[currentIndex]->onEnter(ctx);
  }

  void update(AppContext &ctx, float dt, const Events &ev)
  {
    if (scenes.empty())
      return;
    scenes[currentIndex]->update(ctx, dt, ev);
  }

  void render(AppContext &ctx)
  {
    if (scenes.empty())
      return;
    scenes[currentIndex]->render(ctx);
  }

private:
  std::vector<std::unique_ptr<Scene>> scenes;
  size_t currentIndex;
};

// ========================================================================
//  Scenes
// ========================================================================
class SceneCube final : public Scene
{
public:
  const char *name() const override { return "Cube"; }

  void init(AppContext &) override {}

  void onEnter(AppContext &ctx) override
  {
    ctx.canvas.fillScreen(TFT_BLACK);
  }

  void update(AppContext &, float dt, const Events &ev) override
  {
    uint32_t now = millis();
    for (const auto &c : ev.fired)
    {
      if (c.id == 1)
        boost += 1.2f;
      if (c.id == 2)
      {
        wire = true;
        until = now + 300;
      }
    }
    boost *= expf(-dt * 1.8f);
    rx += dt * (0.7f + boost);
    ry += dt * (0.9f + 0.5f * boost);
    if (wire && now > until)
      wire = false;
  }

  void render(AppContext &ctx) override
  {
    auto &g = ctx.canvas;
    int W = ctx.width;
    int H = ctx.height;

    g.fillScreen(TFT_BLACK);

    const float fov = 60.0f * (float)M_PI / 180.0f;
    uint16_t edge = TFT_BLACK;

    std::vector<Vec3> tv(verts.size());
    for (size_t i = 0; i < verts.size(); ++i)
    {
      Vec3 v = RY(RX(verts[i], rx), ry);
      v.x *= 1.2f;
      v.y *= 1.2f;
      v.z *= 1.2f;
      tv[i] = v;
    }

    for (const auto &t : tris)
    {
      const Vec3 &a = tv[t.a];
      const Vec3 &b = tv[t.b];
      const Vec3 &c = tv[t.c];

      float zavg = (a.z + b.z + c.z) / 3.0f;
      float q = 0.75f - 0.15f * zavg;
      q = std::max(0.1f, std::min(1.0f, q));
      uint8_t I = (uint8_t)(q * 255);
      uint16_t col = Color565::rgb(I, (uint8_t)(I * 0.8f), (uint8_t)(I * 0.6f));

      float ax, ay, bx, by, cx, cy;
      if (!project(a, W, H, fov, ax, ay))
        continue;
      if (!project(b, W, H, fov, bx, by))
        continue;
      if (!project(c, W, H, fov, cx, cy))
        continue;

      if (!wire)
        g.fillTriangle((int)ax, (int)ay, (int)bx, (int)by, (int)cx, (int)cy, col);
      g.drawTriangle((int)ax, (int)ay, (int)bx, (int)by, (int)cx, (int)cy, edge);
    }

    g.setTextDatum(TC_DATUM);
    g.setTextColor(TFT_WHITE, TFT_BLACK);
    g.drawString("CUBE (Audio Task)", W / 2, 10);
  }

private:
  struct Vec3
  {
    float x, y, z;
  };
  struct Tri
  {
    int a, b, c;
  };

  float rx = 0.0f;
  float ry = 0.0f;
  float boost = 0.0f;
  bool wire = false;
  uint32_t until = 0;

  std::vector<Vec3> verts = {
      {-1, -1, -1}, {+1, -1, -1}, {+1, +1, -1}, {-1, +1, -1}, {-1, -1, +1}, {+1, -1, +1}, {+1, +1, +1}, {-1, +1, +1}};

  std::vector<Tri> tris = {
      {0, 1, 2}, {0, 2, 3}, {4, 6, 5}, {4, 7, 6}, {0, 4, 5}, {0, 5, 1}, {3, 2, 6}, {3, 6, 7}, {1, 5, 6}, {1, 6, 2}, {0, 3, 7}, {0, 7, 4}};

  static inline Vec3 RX(const Vec3 &v, float a)
  {
    float c = cosf(a), s = sinf(a);
    return {v.x, c * v.y - s * v.z, s * v.y + c * v.z};
  }

  static inline Vec3 RY(const Vec3 &v, float a)
  {
    float c = cosf(a), s = sinf(a);
    return {c * v.x + s * v.z, v.y, -s * v.x + c * v.z};
  }

  static bool project(const Vec3 &v, int W, int H, float fov, float &sx, float &sy)
  {
    float z = v.z - 4.0f;
    if (z >= -0.1f)
      return false;
    float f = 1.0f / tanf(fov * 0.5f);
    float px = (v.x * f) / -z;
    float py = (v.y * f) / -z;
    sx = (px * 0.5f + 0.5f) * (float)W;
    sy = (py * 0.5f + 0.5f) * (float)H;
    return true;
  }
};

class SceneBars final : public Scene
{
public:
  const char *name() const override { return "Bars"; }

  void init(AppContext &) override {}

  void onEnter(AppContext &ctx) override
  {
    ctx.canvas.fillScreen(Color565::rgb(20, 30, 45));
  }

  void update(AppContext &, float dt, const Events &ev) override
  {
    for (const auto &c : ev.fired)
    {
      if (c.id == 1)
        thick = 20.0f;
      if (c.id == 101)
        flash = std::max(flash, c.a);
    }

    phase += dt * 1.3f;
    thick += (12.0f - thick) * (1.0f - expf(-dt * 6.0f));
    flash *= expf(-dt * 6.0f);
  }

  void render(AppContext &ctx) override
  {
    auto &g = ctx.canvas;
    int W = ctx.width;
    int H = ctx.height;

    uint8_t R = (uint8_t)(20 + 220 * flash);
    uint8_t G = (uint8_t)(30 + 220 * flash * 0.8f);
    uint8_t B = (uint8_t)(45 + 220 * flash * 0.6f);

    g.fillScreen(Color565::rgb(R, G, B));

    for (int y = 0; y < H; ++y)
    {
      float k = 0.5f + 0.5f * sinf(phase + y * 0.04f);
      uint8_t r = (uint8_t)(80 + 160 * k);
      uint8_t gg = (uint8_t)(40 + 110 * k);
      uint8_t b = (uint8_t)(30 + 80 * k);
      g.drawFastHLine(0, y, W, Color565::rgb(r, gg, b));
    }

    int y = (int)(H * 0.5f + (H * 0.25f) * sinf(phase * 1.7f));
    int th = (int)thick;
    if (y >= 0 && y < H)
    {
      g.fillRect(0, y - th / 2, W, th, Color565::rgb(255, 220, 90));
      g.drawRect(0, y - th / 2, W, th, TFT_BLACK);
    }

    g.setTextDatum(TC_DATUM);
    g.setTextColor(TFT_WHITE, Color565::rgb(R, G, B));
    g.drawString("BARS (Audio Task)", W / 2, 10);
  }

private:
  float phase = 0.0f;
  float thick = 12.0f;
  float flash = 0.0f;
};

// ========================================================================
//  Audio task plumbing
// ========================================================================
struct AudioMsg
{
  int id;
  float a;
};

class AudioEngine
{
public:
  AudioEngine()
      : tx(nullptr), sampleRate(44100),
        bck(GPIO_NUM_19), ws(GPIO_NUM_33), dout(GPIO_NUM_22),
        clickEnv(0.0f), snareEnv(0.0f), phase(0.0f) {}

  void setPins(gpio_num_t bck_, gpio_num_t ws_, gpio_num_t dout_)
  {
    bck = bck_;
    ws = ws_;
    dout = dout_;
  }

  bool initI2S(int rate)
  {
    sampleRate = rate;

    i2s_chan_config_t chan_cfg = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_1, I2S_ROLE_MASTER);
    if (i2s_new_channel(&chan_cfg, &tx, nullptr) != ESP_OK)
      return false;

    i2s_std_clk_config_t clk = I2S_STD_CLK_DEFAULT_CONFIG(sampleRate);
    // clk.clk_src       = I2S_CLK_SRC_APLL;
    // clk.mclk_multiple = I2S_MCLK_MULTIPLE_256;

    i2s_std_slot_config_t slot = I2S_STD_PCM_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO);

    i2s_std_gpio_config_t gpio = {.mclk = I2S_GPIO_UNUSED, .bclk = bck, .ws = ws, .dout = dout, .din = I2S_GPIO_UNUSED};

    i2s_std_config_t std_cfg = {.clk_cfg = clk, .slot_cfg = slot, .gpio_cfg = gpio};

    if (i2s_channel_init_std_mode(tx, &std_cfg) != ESP_OK)
      return false;
    return i2s_channel_enable(tx) == ESP_OK;
  }

  void handleMsg(const AudioMsg &m)
  {
    // ids: 1=KICK, 2=SNARE
    if (m.id == 1)
      clickEnv = 1.0f;
    if (m.id == 2)
      snareEnv = 1.0f;
  }

  void renderBlock()
  {
    // push a small block of PCM each iteration
    const int N = 256;
    int16_t buf[N * 2];
    float dt = 1.0f / (float)sampleRate;

    for (int i = 0; i < N; ++i)
    {
      phase += 2.0f * (float)M_PI * 220.0f * dt;
      if (phase > 2.0f * (float)M_PI)
        phase -= 2.0f * (float)M_PI;

      float v = 0.12f * sinf(phase);

      if (clickEnv > 0.0001f)
      {
        v += 0.40f * clickEnv;
        clickEnv *= 0.93f;
      }
      if (snareEnv > 0.0001f)
      {
        float n = ((float)rand() / (float)RAND_MAX) * 2.0f - 1.0f;
        v += 0.25f * n * snareEnv;
        snareEnv *= 0.92f;
      }

      float sF = std::max(-1.0f, std::min(1.0f, v));
      int16_t s = (int16_t)(sF * 32767.0f);
      buf[i * 2 + 0] = s;
      buf[i * 2 + 1] = s;
    }

    size_t wr = 0;
    if (tx)
    {
      i2s_channel_write(tx, (const void *)buf, sizeof(buf), &wr, portMAX_DELAY);
    }
  }

private:
  i2s_chan_handle_t tx;
  uint32_t sampleRate;
  gpio_num_t bck, ws, dout;
  float clickEnv, snareEnv, phase;
};

class AudioTask
{
public:
  AudioTask() : queue(nullptr), task(nullptr), started(false) {}

  void configurePins(gpio_num_t bck, gpio_num_t ws, gpio_num_t dout)
  {
    engine.setPins(bck, ws, dout);
  }

  bool start(int sampleRate, int queueLen = 32, uint32_t stackWords = 4096, UBaseType_t prio = 3, BaseType_t core = 1)
  {
    if (started)
      return true;
    queue = xQueueCreate(queueLen, sizeof(AudioMsg));
    if (!queue)
      return false;
    if (!engine.initI2S(sampleRate))
      return false;

    // create task
    BaseType_t ok = xTaskCreatePinnedToCore(audioTaskEntry, "audio", stackWords, this, prio, &task, core);
    if (ok != pdPASS)
      return false;
    started = true;
    return true;
  }

  void postEvents(const Events &ev)
  {
    if (!queue)
      return;
    for (const auto &c : ev.fired)
    {
      if (c.id == 1 || c.id == 2)
      {
        AudioMsg m{c.id, c.a};
        // non-blocking; drop if full
        xQueueSend(queue, &m, 0);
      }
    }
  }

  void runLoop()
  {
    // audio thread main loop: consume messages and output continuous audio
    while (true)
    {
      AudioMsg m;
      // drain all pending messages quickly
      while (queue && xQueueReceive(queue, &m, 0) == pdTRUE)
      {
        engine.handleMsg(m);
      }
      engine.renderBlock();
      // yield to other tasks (optional)
      taskYIELD();
    }
  }

private:
  AudioEngine engine;
  QueueHandle_t queue;
  TaskHandle_t task;
  bool started;

  // no 'static' keyword: free function trampoline declared below
  friend void audioTaskEntry(void *pv);
};

// task entry (must have C signature). Not static.
void audioTaskEntry(void *pv)
{
  AudioTask *self = reinterpret_cast<AudioTask *>(pv);
  if (self)
    self->runLoop();
  vTaskDelete(nullptr);
}

// ========================================================================
//  App (CVBS + Sprite + SceneManager + BPM + AudioTask)
// ========================================================================
class App
{
public:
  explicit App(M5UnitRCA &d)
      : disp(d), canvas(&disp), W(216), H(144), startMs(0), lastMs(0) {}

  void begin()
  {
    // --- CVBS configuration ---
    disp.init(216,
              144,
              0,
              0,
              M5UnitRCA::signal_type_t::NTSC_J,
              M5UnitRCA::use_psram_t::psram_no_use,
              26);

    W = disp.width();
    H = disp.height();

    // --- Sprite (off-screen) ---
    canvas.setColorDepth(8);
    canvas.createSprite(W, H);
    canvas.fillScreen(TFT_BLACK);

    ctx = std::unique_ptr<AppContext>(new AppContext{canvas, W, H, 0.0f, 0.0f});

    // --- BPM & cues ---
    uint32_t now = millis();
    beatClock = BeatClock(120.0f, 0.0f, 4.0f, now);

    auto cues = makeCues();
    std::sort(cues.begin(), cues.end(), [](const Cue &a, const Cue &b)
              { return a.beat < b.beat; });
    cueBus = CueBus(cues, true, 16.0f);
    cueBus.reset(beatClock.beat(now));

    // --- Scenes ---
    sceneManager = std::unique_ptr<SceneManager>(new SceneManager());
    sceneManager->add(std::unique_ptr<Scene>(new SceneCube()));
    // sceneManager->add(std::unique_ptr<Scene>(new SceneBars()));
    sceneManager->initAll(*ctx);

    // --- Audio task ---
    audioTask.configurePins(GPIO_NUM_12, GPIO_NUM_0, GPIO_NUM_2);
    audioTask.start(44100);

    startMs = now;
    lastMs = now;
  }

  void tick()
  {
    uint32_t now = millis();
    float t = 0.001f * (float)(now - startMs);
    float dt = 0.001f * (float)(now - lastMs);
    lastMs = now;

    ctx->time = t;
    ctx->beat = beatClock.beat(now);

    Events ev = cueBus.consume(ctx->beat);

    // scene switching
    for (const auto &c : ev.fired)
    {
      if (c.id == 100)
        sceneManager->next(*ctx);
    }

    // feed audio events to audio task
    audioTask.postEvents(ev);

    sceneManager->update(*ctx, dt, ev);
    sceneManager->render(*ctx);

    // single transfer per frame
    canvas.pushSprite(0, 0);
  }

private:
  M5UnitRCA &disp;
  M5Canvas canvas;
  int W;
  int H;
  uint32_t startMs;
  uint32_t lastMs;

  std::unique_ptr<AppContext> ctx;
  BeatClock beatClock;
  CueBus cueBus;
  std::unique_ptr<SceneManager> sceneManager;

  AudioTask audioTask;

  std::vector<Cue> makeCues()
  {
    std::vector<Cue> v;

    // 4/4, 120BPM, 16-beat loop
    for (int bar = 0; bar < 4; ++bar)
    {
      float b0 = bar * 4.0f;
      v.push_back(Cue{b0 + 0.0f, 1, 1.0f, 0, 0});
      v.push_back(Cue{b0 + 2.0f, 2, 1.0f, 0, 0});
    }

    // scene switch near beat 8
    v.push_back(Cue{7.99f, 100, 0, 0, 0});

    // flash on offbeats
    for (int i = 0; i < 16; ++i)
    {
      v.push_back(Cue{i * 1.0f + 0.5f, 101, 0.5f, 0, 0});
    }

    return v;
  }
};

// ========================================================================
//  Globals (no static)
// ========================================================================
M5UnitRCA cvbs;
App app(cvbs);

void setup()
{
  app.begin();
}

void loop()
{
  app.tick();
}
