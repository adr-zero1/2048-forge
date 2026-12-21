#include <stdio.h>
#include <stdlib.h>
#include <stdbool.h>
#include <string.h>
#include <math.h>
#include <time.h>
#include <SDL2/SDL.h>
#include <SDL2/SDL_mixer.h>
#include <SDL2/SDL_ttf.h>

#ifdef _WIN32
#include <direct.h>
#define CHANGE_DIR _chdir
#else
#include <fcntl.h>
#include <signal.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
extern char **environ;
#define CHANGE_DIR chdir
#endif

#define SIZE 4
#define MAX_HIGH_SCORES 5
#define DESIGN_W 1440.0f
#define DESIGN_H 900.0f
#define PI_F 3.14159265f

#define SLIDE_MS 105.0f
#define POP_MS 190.0f

#define PLAYER_SCORES_FILE "player_scores.dat"
#define MACHINE_SCORES_FILE "machine_scores.dat"
#define VS_SCORES_FILE "vs_scores.dat"
#define PLAYER_SAVE_FILE "player_save.dat"
#define MACHINE_SAVE_FILE "machine_save.dat"
#define VS_SAVE_FILE "vs_save.dat"
#define SETTINGS_SAVE_FILE "settings.dat"

#define RL_PROGRESS_FILE "rl_progress.txt"
#define RL_REPLAY_FILE "rl_replay.txt"
#define RL_STOP_FILE "rl_stop"
#define RL_LOG_FILE "rl_log.txt"
#define RL_HISTORY 100
#define RL_REPLAY_MOVES 60000
#define RL_REPLAY_DELAY 500

enum
{
    STATE_MENU = 0,
    STATE_PLAYER = 1,
    STATE_MACHINE = 2,
    STATE_VS = 3,
    STATE_SETTINGS = 4,
    STATE_MODES = 5,
    STATE_SCORES = 6,
    STATE_RL = 7
};

enum
{
    DIR_LEFT = 0,
    DIR_DOWN = 1,
    DIR_RIGHT = 2,
    DIR_UP = 3
};

int machineSpeed = 500;
int musicVolume = 128;
int aiDepth = 4;
int effectsVolume = 90;
int screenShake = 1;

typedef struct
{
    int score;
    char date[20];
    bool is_active;
} HighScore;

typedef struct
{
    int fromRow, fromCol, toRow, toCol;
    int value;
} Slide;

typedef struct
{
    int cell[SIZE][SIZE];
    int score;

    float shownScore;
    float scoreBump;
    float t;
    float slideMs;
    Slide slides[SIZE * SIZE];
    int slideCount;
    bool merged[SIZE][SIZE];
    bool spawned[SIZE][SIZE];
    bool impactPending;

    bool over;
    float coolT;
    bool smoked[SIZE][SIZE];

    bool quiet;
    float x, y, size;
} Board;

typedef struct
{
    float x, y, vx, vy;
    float life, maxLife;
    float size;
    float gravity;
    SDL_Color color;
    int kind;
} Particle;

typedef struct
{
    float x, y, t, maxT, radius;
    SDL_Color color;
} Ring;

typedef struct
{
    float x, y, t;
    int amount;
    SDL_Color color;
} Popup;

typedef struct
{
    char text[64];
    int px;
    SDL_Texture *texture;
    int w, h;
    Uint32 lastUse;
} CachedText;

SDL_Window *window = NULL;
SDL_Renderer *renderer = NULL;
SDL_Texture *glowTexture = NULL;
SDL_Texture *grainTexture = NULL;
Mix_Music *backgroundMusic = NULL;

bool running = true;
int gameState = STATE_MENU;
int nextState = -1;
float stateT = 0;
float clockMs = 0;

int pixelW = 1440, pixelH = 900;
float unit = 1, originX = 0, originY = 0;
float camX = 0, camY = 0;
float shake = 0;
float flash = 0;
float heat = 0.4f;

Board solo, vsPlayer, vsMachine, preview;
float elapsedMs = 0;
float machineTimer = 0;
float vsReplyTimer = -1;
float previewTimer = 0;
bool resultRecorded = false;
bool bestAnnounced = false;

HighScore playerHighScores[MAX_HIGH_SCORES];
HighScore machineHighScores[MAX_HIGH_SCORES];
HighScore vsHighScores[MAX_HIGH_SCORES];

#define MAX_PARTICLES 1400
#define MAX_RINGS 32
#define MAX_POPUPS 32
Particle particles[MAX_PARTICLES];
Ring rings[MAX_RINGS];
Popup popups[MAX_POPUPS];
int nextParticle = 0, nextRing = 0, nextPopup = 0;
float emberDebt = 0;

char toastText[96] = "";
float toastT = 99999;

static float clampf(float v, float lo, float hi)
{
    return v < lo ? lo : (v > hi ? hi : v);
}

static float lerpf(float a, float b, float t)
{
    return a + (b - a) * t;
}

static float easeOut(float t)
{
    t = 1 - clampf(t, 0, 1);
    return 1 - t * t * t;
}

static float easeOutBack(float t)
{
    t = clampf(t, 0, 1) - 1;
    return 1 + 2.4f * t * t * t + 1.4f * t * t;
}

static float randf(float lo, float hi)
{
    return lo + (hi - lo) * ((float)rand() / (float)RAND_MAX);
}

static SDL_Color rgba(int r, int g, int b, int a)
{
    SDL_Color c;
    c.r = (Uint8)r;
    c.g = (Uint8)g;
    c.b = (Uint8)b;
    c.a = (Uint8)a;
    return c;
}

static SDL_Color hex(unsigned int v)
{
    return rgba((v >> 16) & 255, (v >> 8) & 255, v & 255, 255);
}

static SDL_Color mix(SDL_Color a, SDL_Color b, float t)
{
    t = clampf(t, 0, 1);
    return rgba((int)lerpf(a.r, b.r, t), (int)lerpf(a.g, b.g, t),
                (int)lerpf(a.b, b.b, t), (int)lerpf(a.a, b.a, t));
}

static SDL_Color fade(SDL_Color c, float alpha)
{
    c.a = (Uint8)(c.a * clampf(alpha, 0, 1));
    return c;
}

static int levelOf(int value)
{
    int level = 0;
    while (value > 1)
    {
        value >>= 1;
        level++;
    }
    return level;
}

#define INK_BRIGHT 0xF3EEE6
#define INK_SOFT 0xA9A39B
#define IRON 0x23242A
#define IRON_LIGHT 0x31333B
#define EMBER 0xF0701E

static SDL_Color tileColor(int value)
{
    static const unsigned int ramp[] = {
        0x434C59,
        0x637890,
        0x3873B0,
        0x5F55B8,
        0x93439C,
        0xBC3854,
        0xD84426,
        0xEC6A1A,
        0xF7961E,
        0xFDC83F,
        0xFFF3CF,
        0xCFEAFF,
        0x9FD2FF};
    int level = levelOf(value);
    int count = (int)(sizeof(ramp) / sizeof(ramp[0]));
    if (level < 1)
        level = 1;
    if (level > count)
        level = count;
    return hex(ramp[level - 1]);
}

static SDL_Color tileInk(int value)
{
    return value >= 512 ? hex(0x2B1505) : hex(0xFFFFFF);
}

static SDL_Color heatColor(float h)
{
    static const unsigned int ramp[] = {0x2C4668, 0x4B4390, 0x8F2F55, 0xCF4320, 0xF28A22, 0xFFD27A};
    float p = clampf(h, 0, 1) * 5;
    int i = (int)p;
    if (i > 4)
        i = 4;
    return mix(hex(ramp[i]), hex(ramp[i + 1]), p - i);
}

static float px(float x) { return originX + (x + camX) * unit; }
static float py(float y) { return originY + (y + camY) * unit; }

static SDL_Vertex vertex(float x, float y, SDL_Color c)
{
    SDL_Vertex v;
    v.position.x = x;
    v.position.y = y;
    v.color = c;
    v.tex_coord.x = 0;
    v.tex_coord.y = 0;
    return v;
}

static void updateMetrics(void)
{
    SDL_GetRendererOutputSize(renderer, &pixelW, &pixelH);
    unit = fminf(pixelW / DESIGN_W, pixelH / DESIGN_H);
    originX = (pixelW - DESIGN_W * unit) / 2;
    originY = (pixelH - DESIGN_H * unit) / 2;
}

static void drawPanel(float x, float y, float w, float h, float radius, SDL_Color top, SDL_Color bottom)
{
    enum
    {
        STEPS = 8,
        RIM = 4 * (STEPS + 1)
    };
    SDL_Vertex v[1 + RIM * 2];
    int index[RIM * 9];
    int n = 0;

    float left = px(x), up = py(y), pw = w * unit, ph = h * unit;
    if (pw < 1 || ph < 1)
        return;
    float r = fminf(radius * unit, fminf(pw, ph) / 2);

    v[0] = vertex(left + pw / 2, up + ph / 2, mix(top, bottom, 0.5f));
    for (int corner = 0; corner < 4; corner++)
    {
        float cx = (corner == 0 || corner == 3) ? left + pw - r : left + r;
        float cy = (corner < 2) ? up + ph - r : up + r;
        for (int s = 0; s <= STEPS; s++)
        {
            float a = (corner + (float)s / STEPS) * PI_F / 2;
            float dx = cosf(a), dy = sinf(a);
            int i = corner * (STEPS + 1) + s;
            float inner = r - 0.5f, outer = r + 0.5f;
            SDL_Color c = mix(top, bottom, (cy + dy * r - up) / ph);
            v[1 + i] = vertex(cx + dx * inner, cy + dy * inner, c);
            c.a = 0;
            v[1 + RIM + i] = vertex(cx + dx * outer, cy + dy * outer, c);
        }
    }
    for (int i = 0; i < RIM; i++)
    {
        int j = (i + 1) % RIM;
        index[n++] = 0;
        index[n++] = 1 + i;
        index[n++] = 1 + j;
        index[n++] = 1 + i;
        index[n++] = 1 + RIM + i;
        index[n++] = 1 + j;
        index[n++] = 1 + j;
        index[n++] = 1 + RIM + i;
        index[n++] = 1 + RIM + j;
    }
    SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_BLEND);
    SDL_RenderGeometry(renderer, NULL, v, 1 + RIM * 2, index, n);
}

static void drawFlat(float x, float y, float w, float h, float radius, SDL_Color c)
{
    drawPanel(x, y, w, h, radius, c, c);
}

static void drawGlow(float cx, float cy, float w, float h, SDL_Color c)
{
    SDL_FRect r;
    r.x = px(cx - w / 2);
    r.y = py(cy - h / 2);
    r.w = w * unit;
    r.h = h * unit;
    SDL_SetTextureBlendMode(glowTexture, SDL_BLENDMODE_ADD);
    SDL_SetTextureColorMod(glowTexture, c.r, c.g, c.b);
    SDL_SetTextureAlphaMod(glowTexture, c.a);
    SDL_RenderCopyF(renderer, glowTexture, NULL, &r);
}

static void drawSmoke(float cx, float cy, float size, SDL_Color c)
{
    SDL_FRect r;
    r.x = px(cx - size / 2);
    r.y = py(cy - size / 2);
    r.w = size * unit;
    r.h = size * unit;
    SDL_SetTextureBlendMode(glowTexture, SDL_BLENDMODE_BLEND);
    SDL_SetTextureColorMod(glowTexture, c.r, c.g, c.b);
    SDL_SetTextureAlphaMod(glowTexture, c.a);
    SDL_RenderCopyF(renderer, glowTexture, NULL, &r);
}

static void drawRing(float cx, float cy, float radius, float width, SDL_Color c)
{
    enum
    {
        SEG = 56
    };
    SDL_Vertex v[SEG * 3];
    int index[SEG * 12];
    int n = 0;
    SDL_Color clear = c;
    clear.a = 0;
    float x = px(cx), y = py(cy);
    for (int i = 0; i < SEG; i++)
    {
        float a = i * 2 * PI_F / SEG, dx = cosf(a), dy = sinf(a);
        float in = fmaxf(0, radius - width) * unit, mid = radius * unit, out = (radius + width * 0.4f) * unit;
        v[i * 3] = vertex(x + dx * in, y + dy * in, clear);
        v[i * 3 + 1] = vertex(x + dx * mid, y + dy * mid, c);
        v[i * 3 + 2] = vertex(x + dx * out, y + dy * out, clear);
        int j = (i + 1) % SEG;
        for (int k = 0; k < 2; k++)
        {
            index[n++] = i * 3 + k;
            index[n++] = i * 3 + k + 1;
            index[n++] = j * 3 + k;
            index[n++] = j * 3 + k;
            index[n++] = i * 3 + k + 1;
            index[n++] = j * 3 + k + 1;
        }
    }
    SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_ADD);
    SDL_RenderGeometry(renderer, NULL, v, SEG * 3, index, n);
}

#define MAX_FONTS 40
#define MAX_TEXTS 200
TTF_Font *fonts[MAX_FONTS];
int fontPx[MAX_FONTS];
int fontCount = 0;
CachedText texts[MAX_TEXTS];
Uint32 textClock = 0;

static TTF_Font *fontOfSize(int size)
{
    for (int i = 0; i < fontCount; i++)
        if (fontPx[i] == size)
            return fonts[i];
    if (fontCount == MAX_FONTS)
        return fonts[0];
    TTF_Font *font = TTF_OpenFont("assets/fonts/Roboto-Bold.ttf", size);
    if (font == NULL)
        return fontCount > 0 ? fonts[0] : NULL;
    fonts[fontCount] = font;
    fontPx[fontCount++] = size;
    return font;
}

static CachedText *getText(const char *str, float size)
{
    int wanted = (int)(size * unit + 0.5f);
    if (wanted < 6)
        wanted = 6;
    CachedText *slot = &texts[0];
    textClock++;
    for (int i = 0; i < MAX_TEXTS; i++)
    {
        if (texts[i].texture != NULL && texts[i].px == wanted && strcmp(texts[i].text, str) == 0)
        {
            texts[i].lastUse = textClock;
            return &texts[i];
        }
        if (texts[i].lastUse < slot->lastUse)
            slot = &texts[i];
    }
    TTF_Font *font = fontOfSize(wanted);
    if (font == NULL || str[0] == '\0')
        return NULL;
    SDL_Surface *surface = TTF_RenderUTF8_Blended(font, str, rgba(255, 255, 255, 255));
    if (surface == NULL)
        return NULL;
    if (slot->texture != NULL)
        SDL_DestroyTexture(slot->texture);
    slot->texture = SDL_CreateTextureFromSurface(renderer, surface);
    slot->w = surface->w;
    slot->h = surface->h;
    slot->px = wanted;
    slot->lastUse = textClock;
    snprintf(slot->text, sizeof(slot->text), "%s", str);
    SDL_FreeSurface(surface);
    return slot->texture != NULL ? slot : NULL;
}

static float drawTextScaled(const char *str, float x, float y, float size, float align, float scale, SDL_Color c)
{
    CachedText *t = getText(str, size);
    if (t == NULL)
        return 0;
    SDL_FRect r;
    r.w = t->w * scale;
    r.h = t->h * scale;
    r.x = px(x) - r.w * align;
    r.y = py(y) - r.h * 0.5f;
    if (scale == 1)
    {
        r.x = floorf(r.x + 0.5f);
        r.y = floorf(r.y + 0.5f);
    }
    SDL_SetTextureColorMod(t->texture, c.r, c.g, c.b);
    SDL_SetTextureAlphaMod(t->texture, c.a);
    SDL_RenderCopyF(renderer, t->texture, NULL, &r);
    return t->w / unit;
}

static float drawText(const char *str, float x, float y, float size, float align, SDL_Color c)
{
    return drawTextScaled(str, x, y, size, align, 1, c);
}

static void showToast(const char *message)
{
    snprintf(toastText, sizeof(toastText), "%s", message);
    toastT = 0;
}

#define SOUND_RATE 44100
#define STRIKES 13
Mix_Chunk *strikeSound[STRIKES];
Mix_Chunk *slideSound = NULL, *quenchSound = NULL, *tickSound = NULL, *triumphSound = NULL;
bool audioReady = false;

static Mix_Chunk *makeChunk(const float *samples, int count)
{
    Sint16 *data = (Sint16 *)SDL_malloc(count * 2 * sizeof(Sint16));
    if (data == NULL)
        return NULL;
    for (int i = 0; i < count; i++)
    {
        float edge = fminf(1, fminf(i / 60.0f, (count - i) / 400.0f));
        Sint16 s = (Sint16)(clampf(samples[i] * edge, -1, 1) * 32000);
        data[i * 2] = s;
        data[i * 2 + 1] = s;
    }
    return Mix_QuickLoad_RAW((Uint8 *)data, count * 2 * sizeof(Sint16));
}

static void addStrike(float *out, int count, int start, float freq, float gain, float decay)
{
    static const float ratio[4] = {1.0f, 2.76f, 5.40f, 8.93f};
    static const float level[4] = {0.55f, 0.28f, 0.14f, 0.07f};
    for (int i = start; i < count; i++)
    {
        float t = (float)(i - start) / SOUND_RATE, s = 0;
        for (int k = 0; k < 4; k++)
            if (freq * ratio[k] < 16000)
                s += level[k] * sinf(2 * PI_F * freq * ratio[k] * t) * expf(-t * decay * (1 + k * 1.1f));
        out[i] += s * gain;
    }
}

static void buildSounds(void)
{
    static const int scale[5] = {0, 2, 4, 7, 9};
    int capacity = SOUND_RATE * 2;
    float *buf = (float *)SDL_malloc(capacity * sizeof(float));
    if (buf == NULL)
        return;

    for (int i = 0; i < STRIKES; i++)
    {
        int count = SOUND_RATE * 6 / 10;
        memset(buf, 0, capacity * sizeof(float));
        float freq = 196.0f * powf(2, (scale[i % 5] + 12 * (i / 5)) / 12.0f);
        addStrike(buf, count, 0, freq, 0.55f, 7.5f);
        for (int s = 0; s < 500; s++)
            buf[s] += randf(-0.22f, 0.22f) * (1 - s / 500.0f);
        strikeSound[i] = makeChunk(buf, count);
    }

    int count = SOUND_RATE * 9 / 100;
    float low = 0;
    for (int i = 0; i < count; i++)
    {
        low += (randf(-1, 1) - low) * 0.09f;
        buf[i] = low * 0.55f * sinf(PI_F * i / count);
    }
    slideSound = makeChunk(buf, count);

    count = SOUND_RATE * 16 / 10;
    low = 0;
    for (int i = 0; i < count; i++)
    {
        float t = (float)i / SOUND_RATE, noise = randf(-1, 1);
        low += (noise - low) * (0.5f * expf(-t * 1.6f) + 0.03f);
        buf[i] = low * 0.6f * expf(-t * 2.4f) + 0.35f * sinf(2 * PI_F * (92 - 22 * t) * t) * expf(-t * 4);
    }
    quenchSound = makeChunk(buf, count);

    count = SOUND_RATE * 5 / 100;
    memset(buf, 0, capacity * sizeof(float));
    addStrike(buf, count, 0, 740, 0.22f, 70);
    tickSound = makeChunk(buf, count);

    count = SOUND_RATE * 18 / 10;
    memset(buf, 0, capacity * sizeof(float));
    for (int i = 0; i < 6; i++)
        addStrike(buf, count, i * SOUND_RATE / 12, 392.0f * powf(2, (scale[i % 5] + 12 * (i / 5)) / 12.0f), 0.3f, 2.6f);
    triumphSound = makeChunk(buf, count);
    SDL_free(buf);
}

static void playSound(Mix_Chunk *chunk, float gain)
{
    if (!audioReady || chunk == NULL || effectsVolume <= 0)
        return;
    int channel = Mix_PlayChannel(-1, chunk, 0);
    if (channel >= 0)
        Mix_Volume(channel, (int)(clampf(gain, 0, 1) * effectsVolume));
}

static Particle *spawnParticle(void)
{
    Particle *p = &particles[nextParticle];
    nextParticle = (nextParticle + 1) % MAX_PARTICLES;
    memset(p, 0, sizeof(*p));
    return p;
}

static void spawnSparks(float x, float y, float edge, int count, float power, SDL_Color color)
{
    for (int i = 0; i < count; i++)
    {
        Particle *p = spawnParticle();
        float a = randf(0, 2 * PI_F), speed = power * randf(0.25f, 1);
        p->x = x + cosf(a) * edge;
        p->y = y + sinf(a) * edge;
        p->vx = cosf(a) * speed;
        p->vy = sinf(a) * speed - power * 0.25f;
        p->gravity = 900;
        p->life = p->maxLife = randf(0.25f, 0.75f);
        p->size = randf(1.2f, 2.8f);
        p->color = mix(color, hex(0xFFF1C4), randf(0.2f, 0.9f));
        p->kind = 0;
    }
}

static void spawnRing(float x, float y, float radius, float duration, SDL_Color color)
{
    Ring *r = &rings[nextRing];
    nextRing = (nextRing + 1) % MAX_RINGS;
    r->x = x;
    r->y = y;
    r->t = 0;
    r->maxT = duration;
    r->radius = radius;
    r->color = color;
}

static void spawnSmoke(float x, float y)
{
    for (int i = 0; i < 4; i++)
    {
        Particle *p = spawnParticle();
        p->x = x + randf(-30, 30);
        p->y = y + randf(-20, 20);
        p->vx = randf(-12, 12);
        p->vy = randf(-70, -30);
        p->life = p->maxLife = randf(0.8f, 1.6f);
        p->size = randf(50, 95);
        p->color = rgba(150, 152, 160, 60);
        p->kind = 2;
    }
}

static void clearEffects(void)
{
    for (int i = 0; i < MAX_PARTICLES; i++)
        if (particles[i].kind != 1)
            particles[i].life = 0;
    for (int i = 0; i < MAX_RINGS; i++)
        rings[i].maxT = 0;
    for (int i = 0; i < MAX_POPUPS; i++)
        popups[i].amount = 0;
    shake = 0;
    flash = 0;
}

static void updateEffects(float dt)
{
    float s = dt / 1000;

    emberDebt += s * lerpf(5, 42, heat);
    float halfExtra = originX / unit;
    while (emberDebt > 1)
    {
        emberDebt -= 1;
        Particle *p = spawnParticle();
        p->x = randf(-halfExtra, DESIGN_W + halfExtra);
        p->y = DESIGN_H + originY / unit + 10;
        p->vx = randf(-14, 14);
        p->vy = -randf(45, 150);
        p->life = p->maxLife = randf(3, 7.5f);
        p->size = randf(1.5f, 4.2f);
        p->color = mix(heatColor(heat), hex(0xFFE0A0), randf(0, 0.45f));
        p->kind = 1;
    }

    for (int i = 0; i < MAX_PARTICLES; i++)
    {
        Particle *p = &particles[i];
        if (p->life <= 0)
            continue;
        p->life -= s;
        p->vy += p->gravity * s;
        if (p->kind == 1)
            p->vx += sinf(clockMs * 0.0011f + i) * 22 * s;
        p->x += p->vx * s;
        p->y += p->vy * s;
    }
    for (int i = 0; i < MAX_RINGS; i++)
        rings[i].t += dt;
    for (int i = 0; i < MAX_POPUPS; i++)
        popups[i].t += dt;

    shake *= expf(-dt / 85);
    flash *= expf(-dt / 130);
    toastT += dt;
}

static void drawEmbers(void)
{
    for (int i = 0; i < MAX_PARTICLES; i++)
    {
        Particle *p = &particles[i];
        if (p->life <= 0 || p->kind != 1)
            continue;
        float k = p->life / p->maxLife;
        float flicker = 0.75f + 0.25f * sinf(clockMs * 0.012f + i * 1.7f);
        float a = clampf(fminf(k * 2.2f, (1 - k) * 8), 0, 1) * flicker;
        drawGlow(p->x, p->y, p->size * 5, p->size * 5, fade(p->color, a * 0.55f));
        drawGlow(p->x, p->y, p->size * 1.7f, p->size * 1.7f, fade(p->color, a));
    }
}

static void drawEffects(void)
{
    for (int i = 0; i < MAX_RINGS; i++)
    {
        Ring *r = &rings[i];
        if (r->maxT <= 0 || r->t >= r->maxT)
            continue;
        float k = r->t / r->maxT;
        drawRing(r->x, r->y, r->radius * easeOut(k), 26 * (1 - k) + 3, fade(r->color, (1 - k) * 0.6f));
    }
    for (int i = 0; i < MAX_PARTICLES; i++)
    {
        Particle *p = &particles[i];
        if (p->life <= 0 || p->kind == 1)
            continue;
        float k = p->life / p->maxLife;
        if (p->kind == 2)
        {
            drawSmoke(p->x, p->y, p->size * (1.6f - k * 0.6f), fade(p->color, sinf(k * PI_F)));
            continue;
        }
        float len = hypotf(p->vx, p->vy);
        if (len < 1)
            continue;
        float dx = p->vx / len, dy = p->vy / len, tail = fminf(len * 0.045f, 34);
        float x = px(p->x), y = py(p->y), w = p->size * unit * 0.6f;
        SDL_Color c = fade(p->color, k * 1.6f), end = c;
        end.a = 0;
        SDL_Vertex v[4];
        v[0] = vertex(x - dy * w, y + dx * w, c);
        v[1] = vertex(x + dy * w, y - dx * w, c);
        v[2] = vertex(x - dx * tail * unit, y - dy * tail * unit, end);
        v[3] = vertex(x + dx * w * 1.5f, y + dy * w * 1.5f, c);
        int index[6] = {0, 1, 2, 0, 1, 3};
        SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_ADD);
        SDL_RenderGeometry(renderer, NULL, v, 4, index, 6);
    }
    for (int i = 0; i < MAX_POPUPS; i++)
    {
        Popup *p = &popups[i];
        if (p->amount == 0 || p->t > 750)
            continue;
        float k = p->t / 750;
        char str[16];
        snprintf(str, sizeof(str), "+%d", p->amount);
        float y = p->y - easeOut(k) * 58, a = clampf((1 - k) * 2.2f, 0, 1);
        drawText(str, p->x + 1.5f, y + 2, 28, 0.5f, rgba(0, 0, 0, (int)(170 * a)));
        drawText(str, p->x, y, 28, 0.5f, fade(p->color, a));
    }
}

static void addRandomTile(Board *b)
{
    int free[SIZE * SIZE], count = 0;
    for (int i = 0; i < SIZE * SIZE; i++)
        if (b->cell[i / SIZE][i % SIZE] == 0)
            free[count++] = i;
    if (count == 0)
        return;
    int spot = free[rand() % count];
    b->cell[spot / SIZE][spot % SIZE] = (rand() % 100) < 90 ? 2 : 4;
    b->spawned[spot / SIZE][spot % SIZE] = true;
}

static bool slideGrid(int grid[SIZE][SIZE], int direction, int *gain, Slide *slides, int *slideCount, bool merged[SIZE][SIZE])
{
    bool moved = false;
    int result[SIZE][SIZE];
    memset(result, 0, sizeof(result));
    *gain = 0;
    if (slideCount != NULL)
        *slideCount = 0;

    for (int line = 0; line < SIZE; line++)
    {
        int target = 0;
        bool canMerge = false;
        for (int step = 0; step < SIZE; step++)
        {
            int along = (direction == DIR_LEFT || direction == DIR_UP) ? step : SIZE - 1 - step;
            bool horizontal = direction == DIR_LEFT || direction == DIR_RIGHT;
            int row = horizontal ? line : along, col = horizontal ? along : line;
            int value = grid[row][col];
            if (value == 0)
                continue;

            int place = target;
            bool merge = false;
            if (canMerge)
            {
                int last = target - 1;
                int a = (direction == DIR_LEFT || direction == DIR_UP) ? last : SIZE - 1 - last;
                if (result[horizontal ? line : a][horizontal ? a : line] == value)
                {
                    place = last;
                    merge = true;
                }
            }
            int a = (direction == DIR_LEFT || direction == DIR_UP) ? place : SIZE - 1 - place;
            int toRow = horizontal ? line : a, toCol = horizontal ? a : line;
            if (merge)
            {
                result[toRow][toCol] = value * 2;
                *gain += value * 2;
                canMerge = false;
                if (merged != NULL)
                    merged[toRow][toCol] = true;
            }
            else
            {
                result[toRow][toCol] = value;
                target++;
                canMerge = true;
            }
            if (toRow != row || toCol != col)
                moved = true;
            if (slides != NULL)
            {
                Slide *s = &slides[(*slideCount)++];
                s->fromRow = row;
                s->fromCol = col;
                s->toRow = toRow;
                s->toCol = toCol;
                s->value = value;
            }
        }
    }
    memcpy(grid, result, sizeof(result));
    return moved;
}

static bool isGameOver(int grid[SIZE][SIZE])
{
    for (int r = 0; r < SIZE; r++)
        for (int c = 0; c < SIZE; c++)
        {
            if (grid[r][c] == 0)
                return false;
            if (c + 1 < SIZE && grid[r][c] == grid[r][c + 1])
                return false;
            if (r + 1 < SIZE && grid[r][c] == grid[r + 1][c])
                return false;
        }
    return true;
}

static int highestTile(const Board *b)
{
    int best = 2;
    for (int i = 0; i < SIZE * SIZE; i++)
        if (b->cell[i / SIZE][i % SIZE] > best)
            best = b->cell[i / SIZE][i % SIZE];
    return best;
}

static int chooseMove(const Board *b)
{
    int bestMove = -1, bestGain = -1;
    for (int dir = 0; dir < 4; dir++)
    {
        int copy[SIZE][SIZE], gain;
        memcpy(copy, b->cell, sizeof(copy));
        if (slideGrid(copy, dir, &gain, NULL, NULL, NULL) && gain * aiDepth > bestGain)
        {
            bestGain = gain * aiDepth;
            bestMove = dir;
        }
    }
    return bestMove;
}

static void settleBoard(Board *b)
{
    memset(b->merged, 0, sizeof(b->merged));
    memset(b->smoked, 0, sizeof(b->smoked));
    for (int i = 0; i < SIZE * SIZE; i++)
        b->spawned[i / SIZE][i % SIZE] = b->cell[i / SIZE][i % SIZE] != 0;
    b->slideCount = 0;
    b->impactPending = false;
    b->slideMs = 0;
    b->t = -120;
    b->shownScore = (float)b->score;
    b->scoreBump = 0;
    b->over = false;
    b->coolT = 0;
}

static void newBoard(Board *b)
{
    memset(b->cell, 0, sizeof(b->cell));
    b->score = 0;
    addRandomTile(b);
    addRandomTile(b);
    settleBoard(b);
}

static void cellCenter(const Board *b, float row, float col, float *x, float *y, float *cellSize)
{
    float gap = b->size * 0.024f;
    float cell = (b->size - gap * (SIZE + 1)) / SIZE;
    *cellSize = cell;
    *x = b->x + gap + col * (cell + gap) + cell / 2;
    *y = b->y + gap + row * (cell + gap) + cell / 2;
}

static void playImpact(Board *b)
{
    int best = 0;
    b->impactPending = false;
    for (int r = 0; r < SIZE; r++)
        for (int c = 0; c < SIZE; c++)
        {
            if (!b->merged[r][c])
                continue;
            int value = b->cell[r][c], level = levelOf(value);
            float x, y, size;
            cellCenter(b, (float)r, (float)c, &x, &y, &size);
            SDL_Color color = tileColor(value);
            float power = b->quiet ? 0.5f : 1;
            spawnSparks(x, y, size * 0.52f, (int)((5 + level * 5) * power), (170 + level * 38) * power, color);
            if (level >= 5)
                spawnRing(x, y, size * (0.7f + level * 0.09f), 340 + level * 22.0f, color);
            if (!b->quiet)
            {
                Popup *p = &popups[nextPopup];
                nextPopup = (nextPopup + 1) % MAX_POPUPS;
                p->x = x;
                p->y = y - size * 0.3f;
                p->t = 0;
                p->amount = value;
                p->color = mix(color, hex(0xFFFFFF), 0.65f);
            }
            if (value > best)
                best = value;
        }
    if (best == 0 || b->quiet)
        return;

    int level = levelOf(best);
    b->scoreBump = 1;
    playSound(strikeSound[SDL_min(level - 1, STRIKES - 1)], 0.45f + level * 0.045f);
    if (level >= 7)
    {
        shake = fmaxf(shake, (level - 6) * 3.2f);
        flash = fmaxf(flash, (level - 6) * 0.05f);
    }
    if (best >= 2048 && highestTile(b) == best)
    {
        int count = 0;
        for (int i = 0; i < SIZE * SIZE; i++)
            if (b->cell[i / SIZE][i % SIZE] == best)
                count++;
        if (count == 1)
        {
            char message[64];
            snprintf(message, sizeof(message), "%d! White-hot. Keep going.", best);
            showToast(message);
            playSound(triumphSound, 1);
            float cx = b->x + b->size / 2, cy = b->y + b->size / 2;
            for (int i = 0; i < 4; i++)
                spawnRing(cx, cy, b->size * (0.5f + i * 0.28f), 700 + i * 230.0f, i % 2 ? hex(0xF7961E) : hex(0xFFF3CF));
            spawnSparks(cx, cy, b->size * 0.5f, 260, 900, hex(0xFDC83F));
            flash = 0.26f;
        }
    }
}

static bool moveBoard(Board *b, int direction, float slideMs, int forcedCell, int forcedValue)
{
    if (b->impactPending)
        playImpact(b);

    Slide slides[SIZE * SIZE];
    int count, gain;
    bool merged[SIZE][SIZE];
    int grid[SIZE][SIZE];
    memset(merged, 0, sizeof(merged));
    memcpy(grid, b->cell, sizeof(grid));
    if (!slideGrid(grid, direction, &gain, slides, &count, merged))
        return false;

    memcpy(b->cell, grid, sizeof(grid));
    memcpy(b->slides, slides, sizeof(slides));
    memcpy(b->merged, merged, sizeof(merged));
    memset(b->spawned, 0, sizeof(b->spawned));
    b->slideCount = count;
    b->score += gain;
    b->t = 0;
    b->slideMs = slideMs;
    b->impactPending = true;
    if (forcedCell >= 0 && b->cell[forcedCell / SIZE][forcedCell % SIZE] == 0)
    {
        b->cell[forcedCell / SIZE][forcedCell % SIZE] = forcedValue;
        b->spawned[forcedCell / SIZE][forcedCell % SIZE] = true;
    }
    else
        addRandomTile(b);
    b->over = isGameOver(b->cell);
    b->coolT = 0;
    if (!b->quiet)
        playSound(slideSound, 0.5f);
    return true;
}

static void updateBoard(Board *b, float dt)
{
    b->t += dt;
    if (b->impactPending && b->t >= b->slideMs)
        playImpact(b);
    float gap = b->score - b->shownScore;
    b->shownScore = fabsf(gap) < 1 ? b->score : b->shownScore + gap * (1 - expf(-dt / 70));
    b->scoreBump *= expf(-dt / 110);
    if (b->over && b->t > b->slideMs + POP_MS)
        b->coolT += dt;
}

static float coolingOf(Board *b, int row, int col)
{
    if (!b->over || b->coolT <= 0)
        return 0;
    float delay = (row * SIZE + col) * 55.0f;
    if (b->coolT > delay && !b->smoked[row][col] && !b->quiet)
    {
        float x, y, size;
        b->smoked[row][col] = true;
        cellCenter(b, (float)row, (float)col, &x, &y, &size);
        spawnSmoke(x, y);
    }
    return clampf((b->coolT - delay) / 420, 0, 1);
}

static void drawTileGlow(int value, float cx, float cy, float size, float cooling)
{
    int level = levelOf(value);
    if (level < 6 || cooling >= 1)
        return;
    float breath = 0.88f + 0.12f * sinf(clockMs * 0.0035f + level + cx * 0.01f);
    float strength = (0.22f + (level - 6) * 0.09f) * breath * (1 - cooling);
    float spread = size * (1.8f + (level - 6) * 0.1f);
    drawGlow(cx, cy, spread, spread, fade(tileColor(value), strength));
}

static void drawTile(int value, float cx, float cy, float size, float scale, float strike, float cooling, float alpha)
{
    float s = size * scale;
    SDL_Color base = mix(tileColor(value), hex(0x2D2E33), cooling);
    base = mix(base, hex(0xFFFFFF), strike);

    SDL_Color top = fade(mix(base, hex(0xFFFFFF), 0.13f), alpha);
    SDL_Color bottom = fade(mix(base, hex(0x000000), 0.14f), alpha);
    drawPanel(cx - s / 2, cy - s / 2, s, s, size * 0.09f, top, bottom);

    char str[16];
    snprintf(str, sizeof(str), "%d", value);
    int digits = (int)strlen(str);
    float textSize = size * (digits <= 2 ? 0.46f : digits == 3 ? 0.40f : digits == 4 ? 0.32f : 0.26f);
    SDL_Color ink = fade(mix(tileInk(value), hex(0x85868D), cooling), alpha);
    drawTextScaled(str, cx, cy, textSize, 0.5f, scale, ink);
}

static void drawBoard(Board *b, float x, float y, float size)
{
    b->x = x;
    b->y = y;
    b->size = size;
    float cx, cy, cell;

    drawPanel(x, y, size, size, size * 0.03f, rgba(20, 21, 26, 235), rgba(15, 15, 19, 235));
    for (int r = 0; r < SIZE; r++)
        for (int c = 0; c < SIZE; c++)
        {
            cellCenter(b, (float)r, (float)c, &cx, &cy, &cell);
            drawFlat(cx - cell / 2, cy - cell / 2, cell, cell, cell * 0.09f, rgba(38, 39, 46, 220));
        }

    if (b->slideCount > 0 && b->t < b->slideMs)
    {
        for (int i = 0; i < b->slideCount; i++)
        {
            Slide *s = &b->slides[i];
            float k = easeOut(b->t / b->slideMs);
            cellCenter(b, lerpf((float)s->fromRow, (float)s->toRow, k), lerpf((float)s->fromCol, (float)s->toCol, k), &cx, &cy, &cell);
            drawTileGlow(s->value, cx, cy, cell, 0);
        }
        for (int pass = 2; pass >= 0; pass--)
            for (int i = 0; i < b->slideCount; i++)
            {
                Slide *s = &b->slides[i];
                bool still = s->fromRow == s->toRow && s->fromCol == s->toCol;
                if (pass > 0 && (still || levelOf(s->value) < 5))
                    continue;
                float k = easeOut(b->t / b->slideMs - pass * 0.13f);
                cellCenter(b, lerpf((float)s->fromRow, (float)s->toRow, k), lerpf((float)s->fromCol, (float)s->toCol, k), &cx, &cy, &cell);
                drawTile(s->value, cx, cy, cell, 1, 0, 0, pass == 0 ? 1 : 0.28f / pass);
            }
        return;
    }

    float after = b->t - b->slideMs;
    for (int r = 0; r < SIZE; r++)
        for (int c = 0; c < SIZE; c++)
            if (b->cell[r][c] != 0 && (!b->spawned[r][c] || after > 0))
            {
                cellCenter(b, (float)r, (float)c, &cx, &cy, &cell);
                drawTileGlow(b->cell[r][c], cx, cy, cell, coolingOf(b, r, c));
            }
    for (int pass = 0; pass < 2; pass++)
        for (int r = 0; r < SIZE; r++)
            for (int c = 0; c < SIZE; c++)
            {
                int value = b->cell[r][c];
                if (value == 0 || b->merged[r][c] != (pass == 1))
                    continue;
                float scale = 1, strike = 0;
                if (b->merged[r][c] && after < POP_MS)
                {
                    float k = after / POP_MS;
                    scale = 1 + 0.17f * sinf(PI_F * sqrtf(clampf(k, 0, 1)));
                    strike = 0.75f * (1 - k) * (1 - k);
                }
                else if (b->spawned[r][c])
                {
                    if (after <= 0)
                        continue;
                    scale = easeOutBack(after / POP_MS);
                }
                cellCenter(b, (float)r, (float)c, &cx, &cy, &cell);
                drawTile(value, cx, cy, cell, scale, strike, coolingOf(b, r, c), 1);
            }
}

static bool validGrid(int grid[SIZE][SIZE])
{
    int tiles = 0;
    for (int i = 0; i < SIZE * SIZE; i++)
    {
        int v = grid[i / SIZE][i % SIZE];
        if (v == 0)
            continue;
        if (v < 2 || v > 131072 || (v & (v - 1)) != 0)
            return false;
        tiles++;
    }
    return tiles > 0;
}

static bool saveGame(int mode)
{
    const char *name = mode == STATE_PLAYER ? PLAYER_SAVE_FILE : mode == STATE_MACHINE ? MACHINE_SAVE_FILE : VS_SAVE_FILE;
    FILE *file = fopen(name, "wb");
    if (file == NULL)
        return false;
    Uint32 elapsed = (Uint32)elapsedMs;
    size_t written = 0, expected;
    if (mode == STATE_VS)
    {
        expected = SIZE * SIZE * 2 + 3;
        written += fwrite(vsPlayer.cell, sizeof(int), SIZE * SIZE, file);
        written += fwrite(vsMachine.cell, sizeof(int), SIZE * SIZE, file);
        written += fwrite(&vsPlayer.score, sizeof(int), 1, file);
        written += fwrite(&vsMachine.score, sizeof(int), 1, file);
    }
    else
    {
        expected = SIZE * SIZE + 2;
        written += fwrite(solo.cell, sizeof(int), SIZE * SIZE, file);
        written += fwrite(&solo.score, sizeof(int), 1, file);
    }
    written += fwrite(&elapsed, sizeof(Uint32), 1, file);
    return fclose(file) == 0 && written == expected;
}

static bool loadGame(int mode)
{
    const char *name = mode == STATE_PLAYER ? PLAYER_SAVE_FILE : mode == STATE_MACHINE ? MACHINE_SAVE_FILE : VS_SAVE_FILE;
    FILE *file = fopen(name, "rb");
    if (file == NULL)
        return false;
    int first[SIZE][SIZE], second[SIZE][SIZE], scores[2] = {0, 0};
    int boards = mode == STATE_VS ? 2 : 1;
    Uint32 elapsed = 0;
    size_t got = fread(first, sizeof(int), SIZE * SIZE, file);
    if (boards == 2)
        got += fread(second, sizeof(int), SIZE * SIZE, file);
    got += fread(scores, sizeof(int), boards, file);
    got += fread(&elapsed, sizeof(Uint32), 1, file);
    fclose(file);

    if (got != (size_t)(boards * (SIZE * SIZE + 1) + 1) || !validGrid(first) || isGameOver(first) || scores[0] < 0)
        return false;
    if (boards == 2 && (!validGrid(second) || isGameOver(second) || scores[1] < 0))
        return false;

    Board *a = boards == 2 ? &vsPlayer : &solo;
    memcpy(a->cell, first, sizeof(first));
    a->score = scores[0];
    settleBoard(a);
    if (boards == 2)
    {
        memcpy(vsMachine.cell, second, sizeof(second));
        vsMachine.score = scores[1];
        settleBoard(&vsMachine);
    }
    elapsedMs = (float)elapsed;
    return true;
}

static void saveSettings(void)
{
    FILE *file = fopen(SETTINGS_SAVE_FILE, "wb");
    if (file == NULL)
        return;
    int values[5] = {machineSpeed, musicVolume, aiDepth, effectsVolume, screenShake};
    fwrite(values, sizeof(int), 5, file);
    fclose(file);
}

static void loadSettings(void)
{
    FILE *file = fopen(SETTINGS_SAVE_FILE, "rb");
    if (file == NULL)
        return;
    int values[5] = {machineSpeed, musicVolume, aiDepth, effectsVolume, screenShake};
    size_t got = fread(values, sizeof(int), 5, file);
    fclose(file);
    if (got < 3)
        return;
    machineSpeed = SDL_clamp(values[0], 100, 2000);
    musicVolume = SDL_clamp(values[1], 0, MIX_MAX_VOLUME);
    aiDepth = SDL_clamp(values[2], 1, 8);
    effectsVolume = SDL_clamp(values[3], 0, MIX_MAX_VOLUME);
    screenShake = values[4] != 0;
}

static HighScore *scoresOf(int mode)
{
    return mode == STATE_PLAYER ? playerHighScores : mode == STATE_MACHINE ? machineHighScores : vsHighScores;
}

static const char *scoresFile(int mode)
{
    return mode == STATE_PLAYER ? PLAYER_SCORES_FILE : mode == STATE_MACHINE ? MACHINE_SCORES_FILE : VS_SCORES_FILE;
}

static void loadHighScores(int mode)
{
    FILE *file = fopen(scoresFile(mode), "rb");
    if (file == NULL)
        return;
    HighScore *scores = scoresOf(mode);
    if (fread(scores, sizeof(HighScore), MAX_HIGH_SCORES, file) != MAX_HIGH_SCORES)
        memset(scores, 0, sizeof(HighScore) * MAX_HIGH_SCORES);
    for (int i = 0; i < MAX_HIGH_SCORES; i++)
        scores[i].date[19] = '\0';
    fclose(file);
}

static void resetHighScores(void)
{
    for (int mode = STATE_PLAYER; mode <= STATE_VS; mode++)
    {
        memset(scoresOf(mode), 0, sizeof(HighScore) * MAX_HIGH_SCORES);
        remove(scoresFile(mode));
    }
}

static int bestScore(int mode)
{
    HighScore *scores = scoresOf(mode);
    return scores[0].is_active ? scores[0].score : 0;
}

static void recordScore(int mode, int score)
{
    HighScore *scores = scoresOf(mode);
    int spot = 0;
    while (spot < MAX_HIGH_SCORES && scores[spot].is_active && scores[spot].score > score)
        spot++;
    if (spot == MAX_HIGH_SCORES || (scores[spot].is_active && scores[spot].score == score))
        return;
    for (int i = MAX_HIGH_SCORES - 1; i > spot; i--)
        scores[i] = scores[i - 1];

    time_t now = time(NULL);
    memset(&scores[spot], 0, sizeof(HighScore));
    scores[spot].score = score;
    scores[spot].is_active = true;
    strftime(scores[spot].date, sizeof(scores[spot].date), "%Y-%m-%d %H:%M", localtime(&now));

    FILE *file = fopen(scoresFile(mode), "wb");
    if (file != NULL)
    {
        fwrite(scores, sizeof(HighScore), MAX_HIGH_SCORES, file);
        fclose(file);
    }
}

#define MAX_WIDGETS 16
float mouseX = -1, mouseY = -1;
bool mouseMoved = false, mouseClicked = false, mouseDown = false;
bool keyConfirm = false;
int keyStep = 0;
int keyAdjust = 0;
int focusIndex = 0;
int widgetIndex = 0;
int widgetCount = 0;
int dragIndex = -1;
float widgetHeat[MAX_WIDGETS];
bool confirmReset = false;

static void goTo(int state)
{
    if (nextState < 0)
        nextState = state;
}

static bool uiFocus(int id, float x, float y, float w, float h, float dt)
{
    bool inside = mouseX >= x && mouseX < x + w && mouseY >= y && mouseY < y + h;
    if (inside && (mouseMoved || mouseClicked) && focusIndex != id)
    {
        focusIndex = id;
        playSound(tickSound, 0.35f);
    }
    float target = focusIndex == id ? 1.0f : 0.0f;
    widgetHeat[id] += (target - widgetHeat[id]) * (1 - expf(-dt / 65));
    return inside;
}

static bool uiButton(const char *label, const char *detail, float x, float y, float w, float h, bool enabled, float dt)
{
    int id = widgetIndex++;
    if (id >= MAX_WIDGETS)
        return false;
    bool inside = uiFocus(id, x, y, w, h, dt);
    float k = widgetHeat[id];

    drawPanel(x, y, w, h, 12, hex(IRON_LIGHT), hex(IRON));
    if (k > 0.01f && enabled)
    {
        drawGlow(x + w * k / 2, y + h / 2, w * k * 1.25f, h * 2.5f, fade(hex(EMBER), 0.28f * k));
        SDL_Rect clip;
        clip.x = (int)(px(x) - 2);
        clip.y = (int)(py(y) - 2);
        clip.w = (int)(w * unit * k) + 3;
        clip.h = (int)(h * unit) + 5;
        SDL_RenderSetClipRect(renderer, &clip);
        drawPanel(x, y, w, h, 12, hex(0xF58A2A), hex(0xD9501A));
        SDL_RenderSetClipRect(renderer, NULL);
    }
    else if (k > 0.01f)
        drawFlat(x, y, w, h, 12, rgba(255, 255, 255, (int)(14 * k)));

    SDL_Color ink = enabled ? hex(INK_BRIGHT) : hex(0x7D7B7A);
    if (detail != NULL)
    {
        float inset = 26 + 6 * k;
        drawText(label, x + inset, y + h * 0.35f, 27, 0, enabled ? mix(ink, hex(0x1F0D03), k) : ink);
        drawText(detail, x + inset, y + h * 0.70f, 17, 0, enabled ? mix(hex(INK_SOFT), hex(0x3A1806), k) : ink);
    }
    else
        drawText(label, x + w / 2, y + h / 2, 25, 0.5f, enabled ? mix(ink, hex(0x1F0D03), k) : ink);

    bool pressed = enabled && nextState < 0 && ((inside && mouseClicked) || (focusIndex == id && keyConfirm));
    if (pressed)
    {
        mouseClicked = false;
        keyConfirm = false;
        playSound(strikeSound[4], 0.4f);
    }
    return pressed;
}

static bool uiSlider(const char *label, const char *shown, int *value, int lo, int hi, int step, float x, float y, float w, float dt)
{
    int id = widgetIndex++;
    int before = *value;
    bool inside = uiFocus(id, x - 20, y - 26, w + 40, 60, dt);
    float k = widgetHeat[id];

    float barX = x + 330, barW = w - 330 - 130;
    if (inside && mouseClicked && mouseX > barX - 20 && mouseX < barX + barW + 20)
        dragIndex = id;
    if (dragIndex == id && (mouseDown || mouseClicked))
        *value = lo + (int)(clampf((mouseX - barX) / barW, 0, 1) * (hi - lo) + 0.5f);
    if (focusIndex == id && keyAdjust != 0)
        *value = SDL_clamp(*value + keyAdjust * step, lo, hi);
    if (!mouseDown)
        dragIndex = -1;

    float amount = (float)(*value - lo) / (hi - lo);
    drawText(label, x, y, 24, 0, mix(hex(INK_SOFT), hex(INK_BRIGHT), 0.4f + 0.6f * k));
    drawFlat(barX, y - 4, barW, 8, 4, hex(IRON_LIGHT));
    SDL_Color hot = heatColor(0.35f + 0.6f * amount);
    if (amount > 0.01f)
        drawFlat(barX, y - 4, barW * amount, 8, 4, hot);
    float knob = 11 + 3 * k;
    drawGlow(barX + barW * amount, y, knob * 6, knob * 6, fade(hot, 0.25f + 0.35f * k));
    drawFlat(barX + barW * amount - knob, y - knob, knob * 2, knob * 2, knob, mix(hot, hex(0xFFFFFF), 0.55f));
    drawText(shown, x + w, y, 24, 1, hex(INK_BRIGHT));
    return *value != before;
}

typedef struct
{
    bool known;
    bool training;
    long games, moves, speed, seconds, average, bestScore, bestTile;
    int reach512, reach1024, reach2048;
    int history[RL_HISTORY];
    int historyCount;
} Progress;

typedef struct
{
    unsigned char direction, cell, value;
} ReplayMove;

Progress progress;
ReplayMove *replay = NULL;
int replayCount = 0, replayNext = 0;
long replayGame = 0;
float replayTimer = 0;
float progressTimer = 0;
float trainerWait = 0;
bool trainerStopping = false;
#ifndef _WIN32
pid_t trainerPid = 0;
#endif

static void readProgress(void)
{
    FILE *file = fopen(RL_PROGRESS_FILE, "r");
    if (file == NULL)
    {
        progress.known = progress.training = false;
        return;
    }
    Progress p;
    memset(&p, 0, sizeof(p));
    char key[32], state[32] = "";
    int version = 0;
    long updated = 0;
    if (fscanf(file, "2048rl %d", &version) == 1 && version == 1)
        while (fscanf(file, "%31s", key) == 1)
        {
            if (strcmp(key, "state") == 0)
            {
                if (fscanf(file, "%31s", state) != 1)
                    break;
                continue;
            }
            long value;
            if (fscanf(file, "%ld", &value) != 1)
                break;
            if (strcmp(key, "time") == 0)
                updated = value;
            else if (strcmp(key, "games") == 0)
                p.games = value;
            else if (strcmp(key, "moves") == 0)
                p.moves = value;
            else if (strcmp(key, "speed") == 0)
                p.speed = value;
            else if (strcmp(key, "seconds") == 0)
                p.seconds = value;
            else if (strcmp(key, "average") == 0)
                p.average = value;
            else if (strcmp(key, "best_score") == 0)
                p.bestScore = value;
            else if (strcmp(key, "best_tile") == 0)
                p.bestTile = value;
            else if (strcmp(key, "reach512") == 0)
                p.reach512 = (int)value;
            else if (strcmp(key, "reach1024") == 0)
                p.reach1024 = (int)value;
            else if (strcmp(key, "reach2048") == 0)
                p.reach2048 = (int)value;
            else if (strcmp(key, "history") == 0)
                for (long i = 0; i < value && i < RL_HISTORY; i++)
                    if (fscanf(file, "%d", &p.history[p.historyCount]) == 1)
                        p.historyCount++;
        }
    fclose(file);
    p.known = version == 1;
    p.training = strcmp(state, "training") == 0 && labs((long)time(NULL) - updated) < 20;
    progress = p;
}

static bool loadReplay(void)
{
    FILE *file = fopen(RL_REPLAY_FILE, "r");
    if (file == NULL)
        return false;
    int version = 0, count = 0, score = 0, grid[SIZE][SIZE];
    long number = 0;
    bool good = fscanf(file, "2048replay %d %ld %d", &version, &number, &score) == 3 && version == 1;
    for (int i = 0; good && i < SIZE * SIZE; i++)
        good = fscanf(file, "%d", &grid[i / SIZE][i % SIZE]) == 1;
    good = good && validGrid(grid) && fscanf(file, "%d", &count) == 1 && count > 0 && count <= RL_REPLAY_MOVES;
    ReplayMove *moves = good ? (ReplayMove *)malloc(count * sizeof(ReplayMove)) : NULL;
    good = moves != NULL;
    for (int i = 0; good && i < count; i++)
    {
        int direction, cell, value;
        good = fscanf(file, "%d %d %d", &direction, &cell, &value) == 3 && direction >= 0 && direction < 4 &&
               cell >= 0 && cell < SIZE * SIZE && (value == 2 || value == 4);
        if (good)
        {
            moves[i].direction = (unsigned char)direction;
            moves[i].cell = (unsigned char)cell;
            moves[i].value = (unsigned char)value;
        }
    }
    fclose(file);
    if (!good)
    {
        free(moves);
        return false;
    }
    free(replay);
    replay = moves;
    replayCount = count;
    replayNext = 0;
    replayGame = number;
    replayTimer = -600;
    memcpy(solo.cell, grid, sizeof(grid));
    solo.score = 0;
    settleBoard(&solo);
    return true;
}

static void playReplay(float dt)
{
    updateBoard(&solo, dt);
    replayTimer += dt;
    if (replay == NULL || solo.over || replayNext >= replayCount)
    {
        if (replayTimer > 3200)
        {
            replayTimer = 0;
            loadReplay();
        }
        return;
    }
    if (replayTimer < RL_REPLAY_DELAY)
        return;
    replayTimer = 0;
    ReplayMove next = replay[replayNext++];
    if (!moveBoard(&solo, next.direction, 140, next.cell, next.value))
        replayNext = replayCount;
}

static bool startTraining(void)
{
    remove(RL_STOP_FILE);
#ifdef _WIN32
    FILE *file = fopen("venv\\Scripts\\python.exe", "rb");
    if (file != NULL)
        fclose(file);
    return system(file != NULL ? "start venv\\Scripts\\python.exe rl.py" : "start python rl.py") == 0;
#else
    char program[] = "venv/bin/python", script[] = "rl.py", option[] = "--from-game";
    char *arguments[] = {program, script, option, NULL};
    if (access(program, X_OK) != 0)
        return false;
    posix_spawn_file_actions_t files;
    posix_spawn_file_actions_init(&files);
    posix_spawn_file_actions_addopen(&files, 1, RL_LOG_FILE, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    posix_spawn_file_actions_adddup2(&files, 1, 2);
    posix_spawnattr_t options;
    sigset_t interrupt;
    sigemptyset(&interrupt);
    sigaddset(&interrupt, SIGINT);
    posix_spawnattr_init(&options);
    posix_spawnattr_setsigdefault(&options, &interrupt);
    posix_spawnattr_setflags(&options, POSIX_SPAWN_SETSIGDEF);
    int error = posix_spawn(&trainerPid, program, &files, &options, arguments, environ);
    posix_spawnattr_destroy(&options);
    posix_spawn_file_actions_destroy(&files);
    if (error != 0)
        trainerPid = 0;
    return error == 0;
#endif
}

static void stopTraining(void)
{
    FILE *file = fopen(RL_STOP_FILE, "w");
    if (file != NULL)
        fclose(file);
}

static void updateTraining(float dt)
{
    trainerWait = fmaxf(0, trainerWait - dt);
    progressTimer -= dt;
    if (progressTimer > 0)
        return;
    progressTimer = 500;
    bool before = progress.training;
    readProgress();
    if (progress.training && !before && !trainerStopping)
        trainerWait = 0;
    if (!progress.training && trainerStopping)
    {
        trainerStopping = false;
        trainerWait = 0;
        showToast("Training stopped, the agent is saved");
    }
#ifndef _WIN32
    int status;
    if (trainerPid > 0 && waitpid(trainerPid, &status, WNOHANG) == trainerPid)
    {
        trainerPid = 0;
        trainerWait = 0;
        if (!WIFEXITED(status) || WEXITSTATUS(status) != 0)
        {
            progress.training = false;
            showToast("Training failed, see rl_log.txt");
        }
    }
#endif
}

static bool inGame(int state)
{
    return state >= STATE_PLAYER && state <= STATE_VS;
}

static bool gameFinished(void)
{
    return gameState == STATE_VS ? (vsPlayer.over || (vsMachine.over && vsReplyTimer < 0)) : solo.over;
}

static void startNewGame(void)
{
    if (gameState == STATE_VS)
    {
        newBoard(&vsPlayer);
        newBoard(&vsMachine);
    }
    else
        newBoard(&solo);
    elapsedMs = 0;
    machineTimer = 0;
    vsReplyTimer = -1;
    resultRecorded = false;
    bestAnnounced = false;
    focusIndex = 0;
    clearEffects();
}

static void enterState(int state)
{
    gameState = state;
    stateT = 0;
    focusIndex = 0;
    dragIndex = -1;
    confirmReset = false;
    memset(widgetHeat, 0, sizeof(widgetHeat));
    clearEffects();
    if (inGame(state))
    {
        startNewGame();
        loadGame(state);
    }
    else if (state == STATE_RL)
    {
        newBoard(&solo);
        progressTimer = 0;
        replayTimer = 0;
        replayCount = replayNext = 0;
        loadReplay();
    }
    else if (state == STATE_MODES)
    {
        newBoard(&preview);
        previewTimer = 0;
    }
}

static void storeGame(void)
{
    if (!inGame(gameState))
        return;
    if (gameFinished())
        startNewGame();
    saveGame(gameState);
}

static void leaveGame(void)
{
    storeGame();
    goTo(STATE_MODES);
}

static void machineReply(void)
{
    vsReplyTimer = -1;
    int dir = chooseMove(&vsMachine);
    if (dir >= 0)
        moveBoard(&vsMachine, dir, SLIDE_MS, -1, 0);
}

static void checkBest(int mode, const Board *b)
{
    int best = bestScore(mode);
    if (bestAnnounced || best == 0 || b->score <= best)
        return;
    bestAnnounced = true;
    char message[64];
    snprintf(message, sizeof(message), "New best score: %d", b->score);
    showToast(message);
    playSound(triumphSound, 0.6f);
}

static void playerMove(int direction)
{
    if (gameFinished() || nextState >= 0)
        return;
    if (gameState == STATE_PLAYER)
        moveBoard(&solo, direction, SLIDE_MS, -1, 0);
    else if (gameState == STATE_VS)
    {
        if (vsReplyTimer >= 0)
            machineReply();
        if (!gameFinished() && moveBoard(&vsPlayer, direction, SLIDE_MS, -1, 0))
            vsReplyTimer = 130;
    }
}

static void updateGame(float dt)
{
    if (gameState == STATE_VS)
    {
        updateBoard(&vsPlayer, dt);
        updateBoard(&vsMachine, dt);
        if (vsReplyTimer >= 0 && (vsReplyTimer -= dt) <= 0)
            machineReply();
    }
    else
    {
        updateBoard(&solo, dt);
        machineTimer += dt;
        if (gameState == STATE_MACHINE && machineTimer > machineSpeed && !solo.over && stateT > 500)
        {
            int dir = chooseMove(&solo);
            if (dir >= 0)
                moveBoard(&solo, dir, fminf(SLIDE_MS, machineSpeed * 0.6f), -1, 0);
            machineTimer = 0;
        }
        checkBest(gameState, &solo);
    }

    if (!gameFinished())
    {
        elapsedMs += dt;
        return;
    }
    if (!resultRecorded)
    {
        resultRecorded = true;
        focusIndex = 0;
        playSound(quenchSound, 0.9f);
        if (gameState != STATE_VS)
            recordScore(gameState, solo.score);
        else if (vsPlayer.over && vsMachine.over)
            recordScore(STATE_VS, SDL_max(vsPlayer.score, vsMachine.score));
        else
            recordScore(STATE_VS, vsPlayer.over ? vsMachine.score : vsPlayer.score);
    }
}

static void formatTime(char *out, size_t size)
{
    int seconds = (int)(elapsedMs / 1000);
    snprintf(out, size, "%02d:%02d", seconds / 60, seconds % 60);
}

static void drawKeyHint(const char *key, const char *action, float x, float y, float textX)
{
    float w = SDL_strlen(key) > 1 ? 74 : 34;
    drawPanel(x, y - 16, w, 32, 7, hex(IRON_LIGHT), hex(IRON));
    drawText(key, x + w / 2, y, 17, 0.5f, hex(INK_BRIGHT));
    drawText(action, x + textX, y, 19, 0, hex(INK_SOFT));
}

static void drawResult(const char *title, const char *detail, const Board *b, float cx, float dt)
{
    float k = easeOut((b->coolT - 950) / 350);
    if (b->coolT < 950)
        return;
    float w = 480, h = 300, x = cx - w / 2, y = 450 - h / 2 + (1 - k) * 24;
    SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_BLEND);
    drawSmoke(cx, y + h / 2, 1100, rgba(0, 0, 0, (int)(170 * k)));
    drawPanel(x, y, w, h, 18, rgba(35, 36, 43, (int)(250 * k)), rgba(24, 24, 29, (int)(250 * k)));
    drawText(title, cx, y + 62, 42, 0.5f, fade(hex(INK_BRIGHT), k));
    drawText(detail, cx, y + 112, 22, 0.5f, fade(hex(INK_SOFT), k));
    if (k < 0.6f)
        return;
    if (uiButton("Play again", NULL, x + 32, y + 158, w - 64, 52, true, dt))
        startNewGame();
    if (uiButton("Back to modes", NULL, x + 32, y + 222, w - 64, 52, true, dt))
        leaveGame();
}

static void drawStat(const char *label, const char *value, float x, float y)
{
    drawText(label, x, y, 19, 0, hex(INK_SOFT));
    drawText(value, x, y + 32, 32, 0, hex(INK_BRIGHT));
}

static void drawSoloScreen(float dt)
{
    char str[64];
    float left = 200, boardX = 600, boardSize = 640, boardY = 130;
    bool player = gameState == STATE_PLAYER;

    drawText(player ? "Player" : "Machine", left, 158, 44, 0, hex(INK_BRIGHT));

    drawText("Score", left, 236, 19, 0, hex(INK_SOFT));
    snprintf(str, sizeof(str), "%d", (int)(solo.shownScore + 0.5f));
    SDL_Color hot = heatColor(0.45f + 0.5f * heat);
    CachedText *t = getText(str, 84);
    float textW = t != NULL ? t->w / unit : 0;
    drawGlow(left + textW / 2, 296, textW * 1.8f + 100, 190, fade(hot, 0.10f + 0.3f * solo.scoreBump));
    drawText(str, left, 296, 84, 0, mix(hex(INK_BRIGHT), mix(hot, hex(0xFFFFFF), 0.35f), solo.scoreBump));

    snprintf(str, sizeof(str), "%d", SDL_max(bestScore(gameState), solo.score));
    drawStat("Best", str, left, 380);
    formatTime(str, sizeof(str));
    drawStat("Time", str, left + 170, 380);

    float y = 560;
    if (player)
    {
        drawKeyHint("Arrows", "Move the tiles", left, y, 90);
        y += 44;
    }
    drawKeyHint("R", "New game", left, y, 90);
    drawKeyHint("S", "Save", left, y + 44, 90);
    drawKeyHint("L", "Load last save", left, y + 88, 90);
    drawKeyHint("Esc", "Save and go back", left, y + 132, 90);

    drawBoard(&solo, boardX, boardY, boardSize);
    drawEffects();
    if (solo.over)
    {
        snprintf(str, sizeof(str), "%d points, best tile %d", solo.score, highestTile(&solo));
        drawResult("Game over", str, &solo, boardX + boardSize / 2, dt);
    }
}

static void drawVsScreen(float dt)
{
    char str[64];
    float size = 540, gap = 80, left = 720 - gap / 2 - size, right = 720 + gap / 2, boardY = 226;
    Board *boards[2] = {&vsPlayer, &vsMachine};

    for (int i = 0; i < 2; i++)
    {
        float x = i == 0 ? left : right;
        drawText(i == 0 ? "You" : "Machine", x, 126, 38, 0, hex(INK_BRIGHT));
        snprintf(str, sizeof(str), "%d", (int)(boards[i]->shownScore + 0.5f));
        SDL_Color hot = heatColor(0.45f + 0.5f * heat);
        drawText(str, x + size, 124, 54, 1, mix(hex(INK_BRIGHT), hot, boards[i]->scoreBump));
    }
    formatTime(str, sizeof(str));
    drawText(str, 720, 64, 26, 0.5f, hex(INK_SOFT));

    static float share = 0.5f;
    float total = vsPlayer.shownScore + vsMachine.shownScore;
    float target = total > 0 ? vsPlayer.shownScore / total : 0.5f;
    share += (target - share) * (1 - expf(-dt / 160));
    float barW = size * 2 + gap, split = left + barW * clampf(share, 0.01f, 0.99f);
    drawFlat(left, 180, barW, 10, 5, hex(0x3873B0));
    drawPanel(left, 180, split - left, 10, 5, hex(0xF7961E), hex(0xEC6A1A));
    drawGlow(split, 185, 90, 60, fade(hex(0xFFD27A), 0.7f));

    drawBoard(&vsPlayer, left, boardY, size);
    drawBoard(&vsMachine, right, boardY, size);

    drawKeyHint("Arrows", "Move", left, 812, 88);
    drawKeyHint("R", "New game", left + 212, 812, 48);
    drawKeyHint("S", "Save", left + 424, 812, 48);
    drawKeyHint("L", "Load last save", left + 590, 812, 48);
    drawKeyHint("Esc", "Save and go back", left + 1160 - 88 - 152, 812, 88);
    drawEffects();

    if (gameFinished())
    {
        const char *title = "Machine wins";
        if (vsPlayer.over && vsMachine.over)
            title = vsPlayer.score > vsMachine.score ? "You win" : vsPlayer.score < vsMachine.score ? "Machine wins" : "It's a tie";
        else if (vsMachine.over)
            title = "You win";
        const char *reason = vsPlayer.over && vsMachine.over ? "Both boards are full" : vsPlayer.over ? "Your board is full" : "The machine's board is full";
        drawResult(title, reason, vsPlayer.over ? &vsPlayer : &vsMachine, 720, dt);
    }
}

static void drawMenuScreen(float dt)
{
    static const char *digits[4] = {"2", "0", "4", "8"};
    static const int look[4] = {64, 256, 1024, 2048};
    float cell = 236, gap = 16, x0 = 204, y0 = 450 - cell - gap / 2;
    drawPanel(x0 - gap, y0 - gap, cell * 2 + gap * 3, cell * 2 + gap * 3, 22, rgba(20, 21, 26, 235), rgba(15, 15, 19, 235));
    for (int i = 0; i < 4; i++)
        if (stateT > 90 + i * 110)
        {
            float breath = 0.85f + 0.15f * sinf(clockMs * 0.002f + i * 1.4f);
            drawGlow(x0 + (i % 2) * (cell + gap) + cell / 2, y0 + (i / 2) * (cell + gap) + cell / 2,
                     cell * 1.9f, cell * 1.9f, fade(tileColor(look[i]), (0.24f + i * 0.06f) * breath));
        }
    for (int i = 0; i < 4; i++)
    {
        float t = stateT - 90 - i * 110;
        if (t <= 0)
            continue;
        float cx = x0 + (i % 2) * (cell + gap) + cell / 2, cy = y0 + (i / 2) * (cell + gap) + cell / 2;
        float scale = 1 + 0.5f * (1 - easeOut(t / 240)), strike = clampf(1 - t / 420, 0, 1);
        if (t - dt <= 0)
        {
            spawnSparks(cx, cy, cell * 0.52f, 40, 420, tileColor(look[i]));
            spawnRing(cx, cy, cell * 0.95f, 480, tileColor(look[i]));
            playSound(strikeSound[3 + i * 2], 0.55f);
        }
        float s = cell * scale;
        SDL_Color base = mix(tileColor(look[i]), hex(0xFFFFFF), strike * 0.8f);
        drawPanel(cx - s / 2, cy - s / 2, s, s, 18, mix(base, hex(0xFFFFFF), 0.13f), mix(base, hex(0x000000), 0.14f));
        drawTextScaled(digits[i], cx, cy, 170, 0.5f, scale, tileInk(look[i]));
    }

    static const char *labels[4] = {"Play", "High scores", "Settings", "Quit"};
    float bx = 800, bw = 436, bh = 98, total = cell * 2 + gap * 3, step = (total - bh) / 3;
    for (int i = 0; i < 4; i++)
        if (uiButton(labels[i], NULL, bx, y0 - gap + i * step, bw, bh, true, dt))
        {
            if (i == 3)
                running = false;
            else
                goTo(i == 0 ? STATE_MODES : i == 1 ? STATE_SCORES : STATE_SETTINGS);
        }
    drawEffects();
}

static void drawModesScreen(float dt)
{
    updateBoard(&preview, dt);
    previewTimer += dt;
    if (previewTimer > 420 && !preview.over)
    {
        int dir = chooseMove(&preview);
        if (dir >= 0)
            moveBoard(&preview, dir, 150, -1, 0);
        previewTimer = 0;
    }
    if (preview.over && preview.coolT > 2600)
        newBoard(&preview);

    drawText("Choose a mode", 180, 134, 48, 0, hex(INK_BRIGHT));
    static const char *names[4] = {"Player", "Machine", "Player vs machine", "RL agent"};
    static const char *details[4] = {
        "Classic 2048, at your own pace",
        "Watch the computer play",
        "Two boards, and it moves each time you do",
        "A neural network that learns by itself"};
    static const int states[4] = {STATE_PLAYER, STATE_MACHINE, STATE_VS, STATE_RL};
    float y = 212;
    for (int i = 0; i < 4; i++, y += 114)
        if (uiButton(names[i], details[i], 180, y, 500, 98, true, dt))
            goTo(states[i]);
    if (uiButton("Back", NULL, 180, y + 8, 160, 56, true, dt))
        goTo(STATE_MENU);

    drawBoard(&preview, 760, 212, 500);
    drawEffects();
}

static void drawScoresScreen(float dt)
{
    static const char *names[3] = {"Player", "Machine", "Player vs machine"};
    drawText("High scores", 150, 134, 48, 0, hex(INK_BRIGHT));
    for (int m = 0; m < 3; m++)
    {
        float w = 364, x = 150 + m * (w + 24), y = 212;
        drawPanel(x, y, w, 500, 18, rgba(30, 31, 37, 235), rgba(21, 21, 26, 235));
        drawText(names[m], x + 28, y + 46, 27, 0, hex(INK_BRIGHT));
        HighScore *scores = scoresOf(STATE_PLAYER + m);
        if (!scores[0].is_active)
        {
            drawText("No finished games yet", x + 28, y + 112, 20, 0, hex(INK_SOFT));
            continue;
        }
        for (int i = 0; i < MAX_HIGH_SCORES && scores[i].is_active; i++)
        {
            char str[32];
            float rowY = y + 118 + i * 80;
            float appear = easeOut((stateT - 120 - m * 60 - i * 55) / 420);
            float amount = (float)scores[i].score / SDL_max(1, scores[0].score);
            SDL_Color hot = heatColor(0.35f + 0.6f * amount * amount);
            snprintf(str, sizeof(str), "%d", scores[i].score);
            drawText(str, x + 28, rowY, 34, 0, fade(hex(INK_BRIGHT), appear));
            drawText(scores[i].date, x + w - 28, rowY + 3, 17, 1, fade(hex(INK_SOFT), appear));
            drawFlat(x + 28, rowY + 27, w - 56, 5, 2.5f, hex(IRON_LIGHT));
            drawFlat(x + 28, rowY + 27, (w - 56) * amount * appear, 5, 2.5f, hot);
        }
    }
    if (uiButton("Back", NULL, 150, 744, 160, 56, true, dt))
        goTo(STATE_MENU);
}

static void drawSettingsScreen(float dt)
{
    char str[32];
    float x = 270, w = 900, y = 232, step = 82;
    drawText("Settings", x, 134, 48, 0, hex(INK_BRIGHT));

    snprintf(str, sizeof(str), "%d ms", machineSpeed);
    uiSlider("Machine move delay", str, &machineSpeed, 100, 2000, 50, x, y, w, dt);
    snprintf(str, sizeof(str), "%d of 8", aiDepth);
    uiSlider("Machine difficulty", str, &aiDepth, 1, 8, 1, x, y + step, w, dt);
    snprintf(str, sizeof(str), "%d%%", musicVolume * 100 / MIX_MAX_VOLUME);
    if (uiSlider("Music", str, &musicVolume, 0, MIX_MAX_VOLUME, 8, x, y + step * 2, w, dt) && audioReady)
        Mix_VolumeMusic(musicVolume);
    snprintf(str, sizeof(str), "%d%%", effectsVolume * 100 / MIX_MAX_VOLUME);
    static float sampleWait = 0;
    sampleWait -= dt;
    if (uiSlider("Sound effects", str, &effectsVolume, 0, MIX_MAX_VOLUME, 8, x, y + step * 3, w, dt) && sampleWait <= 0)
    {
        playSound(strikeSound[6], 0.7f);
        sampleWait = 160;
    }

    if (uiButton(screenShake ? "Screen shake: on" : "Screen shake: off", NULL, x, y + step * 4 - 6, 438, 60, true, dt))
    {
        screenShake = !screenShake;
        if (screenShake)
            shake = 12;
    }
    if (uiButton(confirmReset ? "Press again to erase them all" : "Reset high scores", NULL, x + 462, y + step * 4 - 6, 438, 60, true, dt))
    {
        if (confirmReset)
        {
            resetHighScores();
            showToast("High scores erased");
        }
        confirmReset = !confirmReset;
    }
    if (focusIndex != widgetIndex - 1)
        confirmReset = false;
    if (uiButton("Back", NULL, x, 744, 160, 56, true, dt))
    {
        saveSettings();
        goTo(STATE_MENU);
    }
}

static void drawProgressChart(float x, float y, float w, float h)
{
    drawPanel(x, y, w, h, 12, rgba(30, 31, 37, 235), rgba(21, 21, 26, 235));
    drawText("Average score", x + 18, y + 24, 17, 0, hex(INK_SOFT));
    int n = progress.historyCount, top = 1;
    for (int i = 0; i < n; i++)
        top = SDL_max(top, progress.history[i]);
    if (n < 2)
    {
        drawText("The curve appears after a few seconds", x + 18, y + h / 2 + 10, 17, 0, hex(0x7D7B7A));
        return;
    }
    float left = x + 18, right = x + w - 18, low = y + h - 16, high = y + 46;
    SDL_Vertex v[RL_HISTORY * 5];
    int index[RL_HISTORY * 18], count = 0;
    for (int i = 0; i < n; i++)
    {
        float k = (float)progress.history[i] / top;
        float cx = px(lerpf(left, right, (float)i / (n - 1))), cy = py(lerpf(low, high, k));
        SDL_Color c = heatColor(0.35f + 0.6f * k), none = c;
        none.a = 0;
        v[i * 5] = vertex(cx, cy, fade(c, 0.38f));
        v[i * 5 + 1] = vertex(cx, py(low), none);
        v[i * 5 + 2] = vertex(cx, cy - 2.4f * unit, none);
        v[i * 5 + 3] = vertex(cx, cy, c);
        v[i * 5 + 4] = vertex(cx, cy + 2.4f * unit, none);
        if (i + 1 == n)
            break;
        static const int strip[3] = {0, 2, 3};
        for (int s = 0; s < 3; s++)
        {
            int a = i * 5 + strip[s], b = a + 5;
            int six[6] = {a, a + 1, b, b, a + 1, b + 1};
            memcpy(&index[count], six, sizeof(six));
            count += 6;
        }
    }
    SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_BLEND);
    SDL_RenderGeometry(renderer, NULL, v, n * 5, index, count);
    float endY = lerpf(low, high, (float)progress.history[n - 1] / top);
    drawGlow(right, endY, 46, 46, fade(hex(0xFFD27A), progress.training ? 0.55f + 0.25f * sinf(clockMs * 0.005f) : 0.35f));
}

static void drawReachBar(const char *tile, int percent, int value, float x, float y, float w)
{
    char str[16];
    drawText(tile, x, y, 20, 0, hex(INK_BRIGHT));
    drawFlat(x + 62, y - 4, w - 62 - 66, 8, 4, hex(IRON_LIGHT));
    if (percent > 0)
        drawFlat(x + 62, y - 4, (w - 62 - 66) * clampf(percent / 100.0f, 0.02f, 1), 8, 4, tileColor(value));
    snprintf(str, sizeof(str), "%d%%", percent);
    drawText(str, x + w, y, 20, 1, hex(INK_SOFT));
}

static void drawRLScreen(float dt)
{
    char str[64];
    float x = 150, w = 470;
    playReplay(dt);

    drawText("RL agent", x, 150, 48, 0, hex(INK_BRIGHT));
    bool busy = trainerWait > 0;
    const char *label = progress.training ? (trainerStopping ? "Saving the agent..." : "Stop training")
                        : busy            ? "Starting..."
                        : progress.known  ? "Continue training"
                                          : "Start training";
    if (uiButton(label, NULL, x, 200, w, 62, !busy && !trainerStopping, dt))
    {
        if (progress.training)
        {
            stopTraining();
            trainerStopping = true;
        }
        else if (startTraining())
            trainerWait = 30000;
        else
            showToast("Python is not set up: see the README");
    }

    if (!progress.known)
    {
        drawText("A neural network starts from zero and", x, 300, 20, 0, hex(INK_SOFT));
        drawText("learns by playing 512 games at once.", x, 328, 20, 0, hex(INK_SOFT));
    }
    else
    {
        snprintf(str, sizeof(str), "%ld", progress.games);
        drawStat("Games", str, x, 300);
        snprintf(str, sizeof(str), "%ld", progress.average);
        drawStat("Average", str, x + 165, 300);
        snprintf(str, sizeof(str), "%ld", progress.bestScore);
        drawStat("Best", str, x + 325, 300);
        drawProgressChart(x, 368, w, 190);
        drawText("Recent games that reach", x, 588, 18, 0, hex(INK_SOFT));
        drawReachBar("512", progress.reach512, 512, x, 620, w);
        drawReachBar("1024", progress.reach1024, 1024, x, 650, w);
        drawReachBar("2048", progress.reach2048, 2048, x, 680, w);
    }

    if (uiButton("Back", NULL, x, 714, 160, 56, true, dt))
        goTo(STATE_MODES);
    if (progress.known)
    {
        long minutes = progress.seconds / 60;
        if (progress.training)
            snprintf(str, sizeof(str), "%ld min, %ld moves per second", minutes, progress.speed);
        else if (minutes < 1)
            snprintf(str, sizeof(str), "Trained for under a minute");
        else
            snprintf(str, sizeof(str), "Trained for %ld min", minutes);
        drawText(str, x + w, 742, 18, 1, hex(INK_SOFT));
    }

    float boardX = 700, size = 590;
    drawBoard(&solo, boardX, 180, size);
    if (replay != NULL)
    {
        snprintf(str, sizeof(str), "Replay of game %ld", replayGame);
        drawText(str, boardX, 146, 24, 0, hex(INK_SOFT));
        snprintf(str, sizeof(str), "%d", (int)(solo.shownScore + 0.5f));
        drawText(str, boardX + size, 142, 44, 1, mix(hex(INK_BRIGHT), heatColor(0.9f), solo.scoreBump));
    }
    else
        drawText("Its games will play here", boardX, 146, 24, 0, hex(INK_SOFT));
    drawEffects();
}

static void drawBackdrop(void)
{
    SDL_Color top = hex(0x0B0C10), low = mix(hex(0x14151B), heatColor(heat), 0.10f);
    SDL_Vertex v[4];
    int index[6] = {0, 1, 2, 1, 3, 2};
    v[0] = vertex(0, 0, top);
    v[1] = vertex((float)pixelW, 0, top);
    v[2] = vertex(0, (float)pixelH, low);
    v[3] = vertex((float)pixelW, (float)pixelH, low);
    SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_NONE);
    SDL_RenderGeometry(renderer, NULL, v, 4, index, 6);

    float breath = 1 + 0.05f * sinf(clockMs * 0.0013f) + 0.03f * sinf(clockMs * 0.0037f);
    float bottom = DESIGN_H + originY / unit, wide = pixelW / unit;
    drawGlow(DESIGN_W / 2, bottom + 40, wide * 1.7f, 760 * breath, fade(heatColor(heat), 0.20f + 0.25f * heat));
    drawGlow(DESIGN_W / 2, bottom + 60, wide * 1.1f, 340 * breath, fade(heatColor(heat + 0.15f), 0.20f + 0.25f * heat));

    SDL_Rect r;
    r.w = r.h = 256;
    for (r.y = 0; r.y < pixelH; r.y += 256)
        for (r.x = 0; r.x < pixelW; r.x += 256)
            SDL_RenderCopy(renderer, grainTexture, NULL, &r);
}

static void drawToast(void)
{
    if (toastT > 2600)
        return;
    float in = easeOut(toastT / 220), out = clampf((2600 - toastT) / 300, 0, 1), k = in * out;
    CachedText *t = getText(toastText, 23);
    if (t == NULL)
        return;
    float w = t->w / unit + 60, y = 22 - (1 - in) * 40;
    drawPanel(720 - w / 2, y, w, 52, 26, fade(hex(0xF58A2A), k), fade(hex(0xD9501A), k));
    drawText(toastText, 720, y + 26, 23, 0.5f, fade(hex(0x1F0D03), k));
}

static float targetHeat(void)
{
    int tile;
    if (gameState == STATE_VS)
        tile = SDL_max(highestTile(&vsPlayer), highestTile(&vsMachine));
    else if (inGame(gameState) || (gameState == STATE_RL && replay != NULL))
        tile = highestTile(&solo);
    else
        return 0.62f;
    return inGame(gameState) && gameFinished() ? 0.05f : clampf((levelOf(tile) - 1) / 10.0f, 0.08f, 1);
}

static void handleKey(const SDL_KeyboardEvent *key)
{
    SDL_Keycode sym = key->keysym.sym;
    if (nextState >= 0)
        return;

    bool playing = inGame(gameState) && !gameFinished();
    if (sym == SDLK_LEFT || sym == SDLK_RIGHT || sym == SDLK_UP || sym == SDLK_DOWN)
    {
        if (playing)
            playerMove(sym == SDLK_LEFT ? DIR_LEFT : sym == SDLK_DOWN ? DIR_DOWN : sym == SDLK_RIGHT ? DIR_RIGHT : DIR_UP);
        else if (sym == SDLK_UP || sym == SDLK_DOWN)
            keyStep += sym == SDLK_DOWN ? 1 : -1;
        else
            keyAdjust += sym == SDLK_RIGHT ? 1 : -1;
        return;
    }
    if (key->repeat)
        return;
    if (sym == SDLK_RETURN || sym == SDLK_KP_ENTER || sym == SDLK_SPACE)
        keyConfirm = !playing;
    else if (sym == SDLK_ESCAPE)
    {
        if (gameState == STATE_MENU)
            running = false;
        else if (inGame(gameState))
            leaveGame();
        else if (gameState == STATE_RL)
            goTo(STATE_MODES);
        else
        {
            if (gameState == STATE_SETTINGS)
                saveSettings();
            goTo(STATE_MENU);
        }
    }
    else if (inGame(gameState))
    {
        if (sym == SDLK_r)
            startNewGame();
        else if (sym == SDLK_s && playing)
            showToast(saveGame(gameState) ? "Game saved" : "Could not save the game");
        else if (sym == SDLK_l)
        {
            if (loadGame(gameState))
            {
                clearEffects();
                resultRecorded = false;
                vsReplyTimer = -1;
                showToast("Last save loaded");
            }
            else
                showToast("There is no saved game to load");
        }
    }
}

static void handleEvents(void)
{
    SDL_Event event;
    int winW = 1, winH = 1;
    SDL_GetWindowSize(window, &winW, &winH);
    float scaleX = (float)pixelW / SDL_max(1, winW), scaleY = (float)pixelH / SDL_max(1, winH);
    mouseMoved = mouseClicked = keyConfirm = false;
    keyStep = keyAdjust = 0;

    while (SDL_PollEvent(&event))
    {
        if (event.type == SDL_QUIT)
            running = false;
        else if (event.type == SDL_KEYDOWN)
            handleKey(&event.key);
        else if (event.type == SDL_MOUSEMOTION)
        {
            mouseX = (event.motion.x * scaleX - originX) / unit;
            mouseY = (event.motion.y * scaleY - originY) / unit;
            mouseMoved = true;
        }
        else if (event.type == SDL_MOUSEBUTTONDOWN && event.button.button == SDL_BUTTON_LEFT)
        {
            mouseX = (event.button.x * scaleX - originX) / unit;
            mouseY = (event.button.y * scaleY - originY) / unit;
            mouseClicked = mouseDown = true;
        }
        else if (event.type == SDL_MOUSEBUTTONUP && event.button.button == SDL_BUTTON_LEFT)
        {
            mouseDown = false;
            dragIndex = -1;
        }
    }
    if (keyStep != 0 && widgetCount > 0)
    {
        focusIndex = (focusIndex + keyStep % widgetCount + widgetCount) % widgetCount;
        playSound(tickSound, 0.35f);
    }
}

static void frame(float dt)
{
    clockMs += dt;
    stateT += dt;
    updateMetrics();
    handleEvents();

    static float leaving = 0;
    if (nextState >= 0)
    {
        leaving += dt;
        if (leaving >= 130)
        {
            enterState(nextState);
            nextState = -1;
            leaving = 0;
        }
    }
    if (inGame(gameState) && nextState < 0)
        updateGame(dt);
    updateTraining(dt);
    heat += (targetHeat() - heat) * (1 - expf(-dt / 700));
    updateEffects(dt);

    camX = camY = 0;
    drawBackdrop();
    drawEmbers();

    float enter = easeOut(stateT / 320);
    if (screenShake)
    {
        camX = shake * sinf(clockMs * 0.093f);
        camY = shake * cosf(clockMs * 0.121f);
    }
    camY += (1 - enter) * 16;
    widgetIndex = 0;
    switch (gameState)
    {
    case STATE_MENU:
        drawMenuScreen(dt);
        break;
    case STATE_MODES:
        drawModesScreen(dt);
        break;
    case STATE_SETTINGS:
        drawSettingsScreen(dt);
        break;
    case STATE_SCORES:
        drawScoresScreen(dt);
        break;
    case STATE_RL:
        drawRLScreen(dt);
        break;
    case STATE_VS:
        drawVsScreen(dt);
        break;
    default:
        drawSoloScreen(dt);
        break;
    }
    widgetCount = SDL_min(widgetIndex, MAX_WIDGETS);
    camX = camY = 0;

    SDL_Rect all = {0, 0, pixelW, pixelH};
    if (flash > 0.01f)
    {
        SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_ADD);
        SDL_SetRenderDrawColor(renderer, 255, 190, 110, (Uint8)(clampf(flash, 0, 1) * 255));
        SDL_RenderFillRect(renderer, &all);
    }
    float dark = nextState >= 0 ? clampf(leaving / 130, 0, 1) : 1 - enter;
    if (dark > 0.004f)
    {
        SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_BLEND);
        SDL_SetRenderDrawColor(renderer, 8, 8, 11, (Uint8)(dark * 255));
        SDL_RenderFillRect(renderer, &all);
    }
    drawToast();
}

static SDL_Texture *makeGlowTexture(void)
{
    const int n = 256;
    SDL_Surface *s = SDL_CreateRGBSurfaceWithFormat(0, n, n, 32, SDL_PIXELFORMAT_RGBA32);
    if (s == NULL)
        return NULL;
    for (int y = 0; y < n; y++)
    {
        Uint8 *row = (Uint8 *)s->pixels + y * s->pitch;
        for (int x = 0; x < n; x++)
        {
            float d = hypotf(x - n / 2 + 0.5f, y - n / 2 + 0.5f) / (n / 2);
            float a = clampf(1 - d, 0, 1);
            row[x * 4] = row[x * 4 + 1] = row[x * 4 + 2] = 255;
            row[x * 4 + 3] = (Uint8)(a * a * (3 - 2 * a) * 255);
        }
    }
    SDL_Texture *t = SDL_CreateTextureFromSurface(renderer, s);
    SDL_FreeSurface(s);
    return t;
}

static SDL_Texture *makeGrainTexture(void)
{
    const int n = 256;
    SDL_Surface *s = SDL_CreateRGBSurfaceWithFormat(0, n, n, 32, SDL_PIXELFORMAT_RGBA32);
    if (s == NULL)
        return NULL;
    for (int y = 0; y < n; y++)
    {
        Uint8 *row = (Uint8 *)s->pixels + y * s->pitch;
        for (int x = 0; x < n; x++)
        {
            row[x * 4] = row[x * 4 + 1] = row[x * 4 + 2] = (Uint8)(rand() % 2 ? 255 : 0);
            row[x * 4 + 3] = (Uint8)(rand() % 9);
        }
    }
    SDL_Texture *t = SDL_CreateTextureFromSurface(renderer, s);
    SDL_FreeSurface(s);
    if (t != NULL)
        SDL_SetTextureBlendMode(t, SDL_BLENDMODE_BLEND);
    return t;
}

static void findAssets(void)
{
    FILE *file = fopen("assets/fonts/Roboto-Bold.ttf", "rb");
    if (file != NULL)
    {
        fclose(file);
        return;
    }
    char *base = SDL_GetBasePath();
    if (base != NULL)
    {
        if (CHANGE_DIR(base) != 0)
            printf("Could not open the game folder: %s\n", base);
        SDL_free(base);
    }
}

static bool startGame(int windowFlags, int width, int height)
{
    if (SDL_Init(SDL_INIT_VIDEO) < 0 || TTF_Init() < 0)
    {
        printf("SDL could not start: %s\n", SDL_GetError());
        return false;
    }
    findAssets();
    srand((unsigned int)time(NULL));
    SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "1");

    window = SDL_CreateWindow("2048", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, width, height,
                              SDL_WINDOW_SHOWN | SDL_WINDOW_ALLOW_HIGHDPI | windowFlags);
    if (window != NULL)
        renderer = SDL_CreateRenderer(window, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
    if (window != NULL && renderer == NULL)
        renderer = SDL_CreateRenderer(window, -1, 0);
    if (renderer == NULL)
    {
        printf("The window could not be created: %s\n", SDL_GetError());
        return false;
    }
    updateMetrics();
    glowTexture = makeGlowTexture();
    grainTexture = makeGrainTexture();
    if (glowTexture == NULL || grainTexture == NULL || fontOfSize(24) == NULL)
    {
        printf("The font could not be loaded: %s\n", TTF_GetError());
        return false;
    }

    loadSettings();
    for (int mode = STATE_PLAYER; mode <= STATE_VS; mode++)
        loadHighScores(mode);
    preview.quiet = true;

    if (SDL_InitSubSystem(SDL_INIT_AUDIO) == 0 && Mix_OpenAudio(SOUND_RATE, AUDIO_S16SYS, 2, 1024) == 0)
    {
        audioReady = true;
        Mix_AllocateChannels(24);
        buildSounds();
        Mix_VolumeMusic(musicVolume);
        backgroundMusic = Mix_LoadMUS("assets/music/background.mp3");
        if (backgroundMusic != NULL)
            Mix_PlayMusic(backgroundMusic, -1);
        else
            printf("The music could not be loaded: %s\n", Mix_GetError());
    }
    else
        printf("No sound: %s\n", SDL_GetError());
    enterState(STATE_MENU);
    return true;
}

static void freeChunk(Mix_Chunk *chunk)
{
    if (chunk == NULL)
        return;
    Uint8 *data = chunk->abuf;
    Mix_FreeChunk(chunk);
    SDL_free(data);
}

static void stopGame(void)
{
#ifndef _WIN32
    if (trainerPid > 0)
        kill(trainerPid, SIGINT);
#endif
    free(replay);
    replay = NULL;
    if (audioReady)
    {
        Mix_HaltChannel(-1);
        Mix_HaltMusic();
        if (backgroundMusic != NULL)
            Mix_FreeMusic(backgroundMusic);
        for (int i = 0; i < STRIKES; i++)
            freeChunk(strikeSound[i]);
        freeChunk(slideSound);
        freeChunk(quenchSound);
        freeChunk(tickSound);
        freeChunk(triumphSound);
        Mix_CloseAudio();
    }
    for (int i = 0; i < MAX_TEXTS; i++)
        if (texts[i].texture != NULL)
            SDL_DestroyTexture(texts[i].texture);
    for (int i = 0; i < fontCount; i++)
        TTF_CloseFont(fonts[i]);
    if (glowTexture != NULL)
        SDL_DestroyTexture(glowTexture);
    if (grainTexture != NULL)
        SDL_DestroyTexture(grainTexture);
    if (renderer != NULL)
        SDL_DestroyRenderer(renderer);
    if (window != NULL)
        SDL_DestroyWindow(window);
    TTF_Quit();
    SDL_Quit();
}

int main(int argc, char *argv[])
{
    (void)argc;
    (void)argv;
    if (!startGame(SDL_WINDOW_FULLSCREEN_DESKTOP, (int)DESIGN_W, (int)DESIGN_H))
    {
        stopGame();
        return 1;
    }

    Uint32 last = SDL_GetTicks();
    while (running)
    {
        Uint32 now = SDL_GetTicks();
        float dt = clampf((float)(now - last), 0, 50);
        last = now;
        frame(dt);
        SDL_RenderPresent(renderer);
        if (SDL_GetTicks() - now < 4)
            SDL_Delay(4);
    }

    storeGame();
    if (gameState == STATE_SETTINGS)
        saveSettings();
    stopGame();
    return 0;
}
