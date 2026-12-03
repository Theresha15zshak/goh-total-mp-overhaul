// Shift+F3: the original Doom (doomgeneric, GPLv2) in a window over the game. A personal build only
// (`python tools/build.py doom`): the engine's sources and the WAD stay in .local_doom and
// %USERPROFILE%\.goh_total_mp_overhaul\doom, never in a release.
//
// Doom runs on a thread of its own and ticks only while its window is open; its clock stops with it, so a closed
// window is a paused game. Each finished frame is copied out under a lock for ui.cpp to upload; keys come from
// ui.cpp's window procedure. Doom's exit() (quit from its menu, I_Error) ends the thread, not the game.
#ifdef GOH_DOOM
#include <windows.h>
#include <shlobj.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <mmsystem.h>
#include "doomgeneric.h"
#include "doomkeys.h"
#include "goh_replay.h"

void dg_controls(void);     // doom_dg.c
void dg_mouse(void);

static HANDLE g_thread;
static volatile LONG g_open, g_state;         // g_state: 0 never started, 1 running, 2 ended
static char g_dir[MAX_PATH], g_wad[MAX_PATH], g_msg[256];
static SRWLOCK g_frame_lock = SRWLOCK_INIT;
static uint32_t g_frame[DOOMGENERIC_RESX * DOOMGENERIC_RESY];
static volatile LONG g_frame_seq;
static SRWLOCK g_key_lock = SRWLOCK_INIT;
static unsigned short g_keys[64];
static unsigned g_key_w, g_key_r;
static uint64_t g_clock_ms, g_clock_at;       // doom's own clock: runs only while the window is open

char *dg_config_dir(void) { return g_dir; }    // d_main.c: M_SetConfigDir(dg_config_dir())

void dg_exit(int code) {
    rc_log("doom: ended (%d)", code);
    InterlockedExchange(&g_state, 2);
    InterlockedExchange(&g_open, 0);
    ExitThread(0);
}

static DWORD WINAPI doom_main(void *arg) {
    (void)arg;
    char *argv[] = {"doom", "-iwad", g_wad, NULL};
    rc_log("doom: starting with %s", g_wad);
    doomgeneric_Create(3, argv);
    dg_controls();
    rc_log("doom: running");
    for (;;) {
        while (!g_open) Sleep(30);
        dg_mouse();
        doomgeneric_Tick();
    }
}

static int find_wad(void) {
    char home[MAX_PATH];
    if (FAILED(SHGetFolderPathA(NULL, CSIDL_PROFILE, NULL, 0, home))) return 0;
    snprintf(g_dir, sizeof g_dir, "%s\\.goh_total_mp_overhaul\\doom\\", home);
    static const char *NAMES[] = {"doom.wad", "doom2.wad", "doomu.wad", "doom1.wad", "freedoom1.wad"};
    for (size_t i = 0; i < sizeof NAMES / sizeof NAMES[0]; i++) {
        snprintf(g_wad, sizeof g_wad, "%s%s", g_dir, NAMES[i]);
        if (GetFileAttributesA(g_wad) != INVALID_FILE_ATTRIBUTES) return 1;
    }
    snprintf(g_msg, sizeof g_msg, "No WAD in %s (doom1.wad, doom.wad, doom2.wad)", g_dir);
    return 0;
}

int doom_toggle(void) {
    if (g_open) { InterlockedExchange(&g_open, 0); return 0; }
    if (g_state == 2) return 0;
    if (!g_state) {
        if (!find_wad()) { rc_log("doom: %s", g_msg); InterlockedExchange(&g_open, 1); return 1; }
        g_clock_at = GetTickCount64();
        InterlockedExchange(&g_state, 1);
        g_thread = CreateThread(NULL, 8 << 20, doom_main, NULL, 0, NULL);
    }
    g_clock_at = GetTickCount64();
    InterlockedExchange(&g_open, 1);
    return 1;
}
int doom_shown(void) { return g_open != 0; }
int doom_running(void) { return g_state == 1; }
const char *doom_message(void) { return g_state == 2 ? "Doom has quit. It starts again with the next game start." : g_msg; }

// the newest frame into out (RESX*RESY 0x00RRGGBB) if it is newer than *seq
int doom_frame(uint32_t *out, LONG *seq) {
    if (g_frame_seq == *seq) return 0;
    AcquireSRWLockShared(&g_frame_lock);
    memcpy(out, g_frame, sizeof g_frame);
    *seq = g_frame_seq;
    ReleaseSRWLockShared(&g_frame_lock);
    return 1;
}

static unsigned char doom_key_of(unsigned vk, int ext) {
    switch (vk) {
    case VK_RETURN: return KEY_ENTER;
    case VK_ESCAPE: return KEY_ESCAPE;
    case VK_LEFT: return KEY_LEFTARROW;
    case VK_RIGHT: return KEY_RIGHTARROW;
    case VK_UP: return KEY_UPARROW;
    case VK_DOWN: return KEY_DOWNARROW;
    case VK_CONTROL: return KEY_FIRE;
    case VK_SPACE: return KEY_USE;
    case VK_SHIFT: return KEY_RSHIFT;
    case VK_MENU: return KEY_RALT;
    case VK_TAB: return KEY_TAB;
    case VK_BACK: return KEY_BACKSPACE;
    case VK_PAUSE: return KEY_PAUSE;
    case VK_OEM_PLUS: return KEY_EQUALS;
    case VK_OEM_MINUS: return KEY_MINUS;
    case VK_OEM_COMMA: return ',';
    case VK_OEM_PERIOD: return '.';
    }
    (void)ext;
    if (vk >= VK_F1 && vk <= VK_F12) return (unsigned char)(KEY_F1 + (vk - VK_F1));
    if ((vk >= '0' && vk <= '9') || (vk >= 'A' && vk <= 'Z')) return (unsigned char)(vk >= 'A' ? vk - 'A' + 'a' : vk);
    return 0;
}

static void push_key(int pressed, unsigned char k) {
    AcquireSRWLockExclusive(&g_key_lock);
    if (g_key_w - g_key_r < 64) g_keys[g_key_w++ % 64] = (unsigned short)((pressed ? 1 : 0) << 8 | k);
    ReleaseSRWLockExclusive(&g_key_lock);
}
void doom_key(int pressed, unsigned vk) {
    unsigned char k = doom_key_of(vk, 0);
    if (!k || !g_open) return;
    push_key(pressed, k);
    if (vk == 'E') push_key(pressed, KEY_USE);     // E opens too (the letter still goes for cheats like idbehold)
}

// ---- the mouse: ui.cpp keeps the cursor in the middle and hands over how far it moved -------------------------
static volatile LONG g_mouse_dx, g_mouse_buttons, g_mouse_new;
void doom_mouse(int dx, int buttons) {
    InterlockedExchangeAdd(&g_mouse_dx, dx);
    InterlockedExchange(&g_mouse_buttons, buttons);
    InterlockedExchange(&g_mouse_new, 1);
}
int dgw_mouse_take(int *dx, int *buttons) {
    if (!InterlockedExchange(&g_mouse_new, 0)) return 0;
    *dx = (int)InterlockedExchange(&g_mouse_dx, 0) * 3;      // a 1080p screen's pixels are small for Doom's turn
    *buttons = (int)g_mouse_buttons;
    return 1;
}

// ---- sound effects: DMX lumps (8-bit unsigned, 11025 Hz mostly) mixed into 44.1 kHz stereo on waveOut -------
#define SR 44100
#define CHANS 16
#define FRAMES 512
#define NBUF 4
typedef struct { const uint8_t *s; uint32_t n; uint64_t pos, step; int l, r; } Chan;   // pos, step: 32.32
static Chan g_ch[CHANS];
static CRITICAL_SECTION g_snd_cs;
static HWAVEOUT g_wave;
static HANDLE g_wave_ev;
static WAVEHDR g_hdr[NBUF];
static int16_t g_buf[NBUF][FRAMES * 2];
static int g_snd_ok;

static void pan(Chan *c, int vol, int sep) {
    if (vol < 0) vol = 0;
    if (vol > 127) vol = 127;
    if (sep < 0) sep = 0;
    if (sep > 254) sep = 254;
    c->l = (254 - sep) * vol / 127;      // 0..254 each, as in Chocolate Doom
    c->r = sep * vol / 127;
}

static void mix(int16_t *out) {
    static int acc[FRAMES * 2];
    memset(acc, 0, sizeof acc);
    EnterCriticalSection(&g_snd_cs);
    if (g_open)
        for (int k = 0; k < CHANS; k++) {
            Chan *c = &g_ch[k];
            if (!c->s) continue;
            for (int i = 0; i < FRAMES; i++) {
                uint32_t at = (uint32_t)(c->pos >> 32);
                if (at >= c->n) { c->s = NULL; break; }
                int v = ((int)c->s[at] - 128) * 64;          // 8-bit to a 16-bit range with room for mixing
                acc[2 * i] += v * c->l / 254;
                acc[2 * i + 1] += v * c->r / 254;
                c->pos += c->step;
            }
        }
    LeaveCriticalSection(&g_snd_cs);
    for (int i = 0; i < FRAMES * 2; i++) out[i] = (int16_t)(acc[i] > 32767 ? 32767 : acc[i] < -32768 ? -32768 : acc[i]);
}

static DWORD WINAPI wave_main(void *arg) {
    (void)arg;
    for (int b = 0; b < NBUF; b++) {
        g_hdr[b].lpData = (LPSTR)g_buf[b];
        g_hdr[b].dwBufferLength = sizeof g_buf[b];
        waveOutPrepareHeader(g_wave, &g_hdr[b], sizeof g_hdr[b]);
        mix(g_buf[b]);
        waveOutWrite(g_wave, &g_hdr[b], sizeof g_hdr[b]);
    }
    for (;;) {
        WaitForSingleObject(g_wave_ev, 50);
        for (int b = 0; b < NBUF; b++)
            if (g_hdr[b].dwFlags & WHDR_DONE) {
                mix(g_buf[b]);
                waveOutWrite(g_wave, &g_hdr[b], sizeof g_hdr[b]);
            }
    }
}

int dgw_sound_init(void) {
    if (g_snd_ok) return 1;
    InitializeCriticalSection(&g_snd_cs);
    WAVEFORMATEX f = {WAVE_FORMAT_PCM, 2, SR, SR * 4, 4, 16, 0};
    g_wave_ev = CreateEventA(NULL, FALSE, FALSE, NULL);
    MMRESULT r = waveOutOpen(&g_wave, WAVE_MAPPER, &f, (DWORD_PTR)g_wave_ev, 0, CALLBACK_EVENT);
    if (r != MMSYSERR_NOERROR) { rc_log("doom: no sound output (%u)", r); return 0; }
    CloseHandle(CreateThread(NULL, 0, wave_main, NULL, 0, NULL));
    g_snd_ok = 1;
    rc_log("doom: sound on");
    return 1;
}
void dgw_sound_shutdown(void) {}

void dgw_sfx_start(int channel, const unsigned char *d, int len, int vol, int sep) {
    if (!g_snd_ok || channel < 0 || channel >= CHANS || len < 8 + 32) return;
    unsigned rate = d[2] | d[3] << 8;
    uint32_t n = (uint32_t)(d[4] | d[5] << 8 | d[6] << 16 | (uint32_t)d[7] << 24);
    if (d[0] != 3 || n > (uint32_t)len - 8 || n <= 32 || !rate) return;
    EnterCriticalSection(&g_snd_cs);
    Chan *c = &g_ch[channel];
    c->s = d + 8 + 16;                  // DMX pads 16 samples at each end
    c->n = n - 32;
    c->pos = 0;
    c->step = ((uint64_t)rate << 32) / SR;
    pan(c, vol, sep);
    LeaveCriticalSection(&g_snd_cs);
}
void dgw_sfx_params(int channel, int vol, int sep) {
    if (!g_snd_ok || channel < 0 || channel >= CHANS) return;
    EnterCriticalSection(&g_snd_cs);
    pan(&g_ch[channel], vol, sep);
    LeaveCriticalSection(&g_snd_cs);
}
void dgw_sfx_stop(int channel) {
    if (!g_snd_ok || channel < 0 || channel >= CHANS) return;
    EnterCriticalSection(&g_snd_cs);
    g_ch[channel].s = NULL;
    LeaveCriticalSection(&g_snd_cs);
}
int dgw_sfx_playing(int channel) { return g_snd_ok && channel >= 0 && channel < CHANS && g_ch[channel].s != NULL; }

// ---- music: the MUS lumps played straight to Windows' own MIDI synth -------------------------------------------
typedef struct { uint8_t *d; int len, start, end; } Song;
static CRITICAL_SECTION g_mus_cs;
static HMIDIOUT g_midi;
static Song *volatile g_song;
static int g_mus_pos, g_mus_loop, g_mus_paused, g_mus_volume = 100, g_mus_ok, g_notes;
static double g_mus_next, g_mus_clock;        // ms of the music clock: the next event's time, now
static uint8_t g_vel[16], g_cvol[16];

static void midi(int a, int b, int c) { midiOutShortMsg(g_midi, (DWORD)((a & 0xff) | (b & 0x7f) << 8 | (c & 0x7f) << 16)); }
static int mchan(int c) { return c == 15 ? 9 : c >= 9 ? c + 1 : c; }
static void notes_off(void) {
    for (int c = 0; c < 16; c++) { midi(0xB0 | c, 123, 0); midi(0xB0 | c, 120, 0); }
    g_notes = 0;
}
static void chan_volume(int mc) { midi(0xB0 | mc, 7, g_cvol[mc] * g_mus_volume / 127); }
static void song_reset(void) {
    for (int c = 0; c < 16; c++) {
        g_vel[c] = 127; g_cvol[c] = 100;
        midi(0xB0 | c, 121, 0);
        midi(0xC0 | c, 0, 0);
        chan_volume(c);
        midi(0xB0 | c, 10, 64);
        midi(0xE0 | c, 0, 64);
    }
}
static int mus_byte(void) { return g_mus_pos < g_song->end ? g_song->d[g_mus_pos++] : -1; }

// one event and the delay after it; 0 at the score's end
static int mus_event(void) {
    static const uint8_t CTRL[10] = {0, 0, 1, 7, 10, 11, 91, 93, 64, 67};
    static const uint8_t SYS[15] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 120, 123, 126, 127, 121};
    int e = mus_byte();
    if (e < 0) return 0;
    int type = (e >> 4) & 7, mc = mchan(e & 15), a, b;
    switch (type) {
    case 0: a = mus_byte(); midi(0x80 | mc, a, 0); break;
    case 1:
        a = mus_byte();
        if (a & 128) g_vel[mc] = (uint8_t)(mus_byte() & 127);
        midi(0x90 | mc, a, g_vel[mc]); g_notes = 1;
        break;
    case 2: a = mus_byte(); midi(0xE0 | mc, (a * 64) & 127, (a * 64) >> 7); break;
    case 3: a = mus_byte(); if (a >= 10 && a <= 14) midi(0xB0 | mc, SYS[a], 0); break;
    case 4:
        a = mus_byte(); b = mus_byte() & 127;
        if (a == 0) midi(0xC0 | mc, b, 0);
        else if (a == 3) { g_cvol[mc] = (uint8_t)b; chan_volume(mc); }
        else if (a > 0 && a < 10) midi(0xB0 | mc, CTRL[a], b);
        break;
    case 6: return 0;
    default: break;
    }
    if (e & 128) {                                  // a delay follows, in 1/140 s
        int t = 0, v;
        do { v = mus_byte(); if (v < 0) return 0; t = t * 128 + (v & 127); } while (v & 128);
        g_mus_next += t * 1000.0 / 140.0;
    }
    return 1;
}

static DWORD WINAPI mus_main(void *arg) {
    (void)arg;
    LARGE_INTEGER f, a, b;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&a);
    for (;;) {
        Sleep(2);
        QueryPerformanceCounter(&b);
        double dt = (double)(b.QuadPart - a.QuadPart) * 1000.0 / (double)f.QuadPart;
        a = b;
        EnterCriticalSection(&g_mus_cs);
        if (!g_song || g_mus_paused || !g_open) {
            if (g_notes) notes_off();
        } else {
            g_mus_clock += dt;
            for (int guard = 0; g_song && g_mus_next <= g_mus_clock && guard < 4000; guard++)
                if (!mus_event()) {
                    if (g_mus_loop) { g_mus_pos = g_song->start; song_reset(); g_mus_next = g_mus_clock; }
                    else { notes_off(); g_song = NULL; }
                }
        }
        LeaveCriticalSection(&g_mus_cs);
    }
}

int dgw_music_init(void) {
    if (g_mus_ok) return 1;
    InitializeCriticalSection(&g_mus_cs);
    MMRESULT r = midiOutOpen(&g_midi, MIDI_MAPPER, 0, 0, CALLBACK_NULL);
    if (r != MMSYSERR_NOERROR) { rc_log("doom: no MIDI output (%u)", r); return 0; }
    timeBeginPeriod(1);
    CloseHandle(CreateThread(NULL, 0, mus_main, NULL, 0, NULL));
    g_mus_ok = 1;
    rc_log("doom: music on");
    return 1;
}
void dgw_music_shutdown(void) {}
void dgw_music_volume(int v) {
    if (!g_mus_ok) return;
    EnterCriticalSection(&g_mus_cs);
    g_mus_volume = v < 0 ? 0 : v > 127 ? 127 : v;
    for (int c = 0; c < 16; c++) chan_volume(c);
    LeaveCriticalSection(&g_mus_cs);
}
void dgw_music_pause(int paused) {
    if (!g_mus_ok) return;
    EnterCriticalSection(&g_mus_cs);
    g_mus_paused = paused;
    LeaveCriticalSection(&g_mus_cs);
}
void *dgw_music_register(const void *data, int len) {
    const uint8_t *d = (const uint8_t *)data;
    if (len < 16 || memcmp(d, "MUS\x1a", 4)) return NULL;
    int score_len = d[4] | d[5] << 8, start = d[6] | d[7] << 8;
    if (start >= len) return NULL;
    Song *s = (Song *)malloc(sizeof *s);
    s->d = (uint8_t *)malloc(len);
    memcpy(s->d, d, len);
    s->len = len; s->start = start;
    s->end = start + score_len <= len ? start + score_len : len;
    return s;
}
void dgw_music_unregister(void *h) {
    Song *s = (Song *)h;
    if (!s) return;
    if (g_mus_ok) {
        EnterCriticalSection(&g_mus_cs);
        if (g_song == s) { notes_off(); g_song = NULL; }
        LeaveCriticalSection(&g_mus_cs);
    }
    free(s->d); free(s);
}
void dgw_music_play(void *h, int looping) {
    if (!g_mus_ok || !h) return;
    EnterCriticalSection(&g_mus_cs);
    notes_off();
    g_song = (Song *)h;
    g_mus_pos = g_song->start;
    g_mus_loop = looping;
    g_mus_clock = g_mus_next = 0;
    song_reset();
    LeaveCriticalSection(&g_mus_cs);
}
void dgw_music_stop(void) {
    if (!g_mus_ok) return;
    EnterCriticalSection(&g_mus_cs);
    notes_off();
    g_song = NULL;
    LeaveCriticalSection(&g_mus_cs);
}
int dgw_music_playing(void) { return g_song != NULL; }

// ---- doomgeneric's platform side -----------------------------------------------------------------------
void DG_Init(void) {}

void DG_DrawFrame(void) {
    AcquireSRWLockExclusive(&g_frame_lock);
    memcpy(g_frame, DG_ScreenBuffer, sizeof g_frame);
    InterlockedIncrement(&g_frame_seq);
    ReleaseSRWLockExclusive(&g_frame_lock);
}

void DG_SleepMs(uint32_t ms) { Sleep(ms); }

uint32_t DG_GetTicksMs(void) {
    uint64_t now = GetTickCount64();
    if (g_open) g_clock_ms += now - g_clock_at;     // a closed window stopped the clock
    g_clock_at = now;
    return (uint32_t)g_clock_ms;
}

int DG_GetKey(int *pressed, unsigned char *key) {
    int got = 0;
    AcquireSRWLockExclusive(&g_key_lock);
    if (g_key_r != g_key_w) {
        unsigned short d = g_keys[g_key_r++ % 64];
        *pressed = d >> 8; *key = (unsigned char)d; got = 1;
    }
    ReleaseSRWLockExclusive(&g_key_lock);
    return got;
}

void DG_SetWindowTitle(const char *title) { (void)title; }
#endif
