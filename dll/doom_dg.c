// Doom's side of dll/doom.c (personal build only): the sound and music modules doomgeneric asks for, the controls
// and the mouse. Built with Doom's own headers and flags (tools/build.py doom_objs); everything Windows is in
// doom.c, behind the dgw_* functions (Doom's `boolean` and windows.h's cannot meet in one file).
#include <stdio.h>
#include <string.h>
#include "doomtype.h"
#include "d_event.h"
#include "doomkeys.h"
#include "i_sound.h"
#include "m_controls.h"
#include "w_wad.h"
#include "z_zone.h"

// asked for by m_config.c / i_sound.c when FEATURE_SOUND is on (SDL's options; nothing reads them here)
int use_libsamplerate = 0;
float libsamplerate_scale = 0.65f;
char *timidity_cfg_path = "";
char *gus_patch_path = "";
unsigned int gus_ram_kb = 1024;

int dgw_sound_init(void);
void dgw_sound_shutdown(void);
void dgw_sfx_start(int channel, const unsigned char *data, int len, int vol, int sep);
void dgw_sfx_params(int channel, int vol, int sep);
void dgw_sfx_stop(int channel);
int dgw_sfx_playing(int channel);
int dgw_music_init(void);
void dgw_music_shutdown(void);
void dgw_music_volume(int volume);
void dgw_music_pause(int paused);
void *dgw_music_register(const void *data, int len);
void dgw_music_unregister(void *song);
void dgw_music_play(void *song, int looping);
void dgw_music_stop(void);
int dgw_music_playing(void);
int dgw_mouse_take(int *dx, int *buttons);

// ---- sound effects ----------------------------------------------------------------------------------------
static boolean g_prefix;
static snddevice_t DEVICES[] = {SNDDEVICE_SB, SNDDEVICE_PAS, SNDDEVICE_GUS, SNDDEVICE_WAVEBLASTER,
                                SNDDEVICE_SOUNDCANVAS, SNDDEVICE_AWE32, SNDDEVICE_GENMIDI, SNDDEVICE_ADLIB};

static boolean sfx_init(boolean use_sfx_prefix) { g_prefix = use_sfx_prefix; return dgw_sound_init() ? true : false; }
static void sfx_shutdown(void) { dgw_sound_shutdown(); }
static int sfx_lump(sfxinfo_t *sfx) {
    char name[16];
    if (sfx->link) sfx = sfx->link;
    snprintf(name, sizeof name, g_prefix ? "ds%s" : "%s", sfx->name);
    return W_GetNumForName(name);
}
static void sfx_update(void) {}
static void sfx_params(int channel, int vol, int sep) { dgw_sfx_params(channel, vol, sep); }
static int sfx_start(sfxinfo_t *sfx, int channel, int vol, int sep) {
    int lump = sfx->lumpnum;
    if (lump < 0) return -1;
    dgw_sfx_start(channel, (const unsigned char *)W_CacheLumpNum(lump, PU_STATIC), W_LumpLength(lump), vol, sep);
    return channel;
}
static void sfx_stop(int channel) { dgw_sfx_stop(channel); }
static boolean sfx_playing(int channel) { return dgw_sfx_playing(channel) ? true : false; }
static void sfx_cache(sfxinfo_t *sounds, int n) { (void)sounds; (void)n; }

sound_module_t DG_sound_module = {
    DEVICES, sizeof DEVICES / sizeof DEVICES[0], sfx_init, sfx_shutdown, sfx_lump, sfx_update, sfx_params,
    sfx_start, sfx_stop, sfx_playing, sfx_cache,
};

// ---- music --------------------------------------------------------------------------------------------------
static boolean mus_init(void) { return dgw_music_init() ? true : false; }
static void mus_shutdown(void) { dgw_music_shutdown(); }
static void mus_volume(int v) { dgw_music_volume(v); }
static void mus_pause(void) { dgw_music_pause(1); }
static void mus_resume(void) { dgw_music_pause(0); }
static void *mus_register(void *data, int len) { return dgw_music_register(data, len); }
static void mus_unregister(void *h) { dgw_music_unregister(h); }
static void mus_play(void *h, boolean looping) { dgw_music_play(h, looping ? 1 : 0); }
static void mus_stop(void) { dgw_music_stop(); }
static boolean mus_playing(void) { return dgw_music_playing() ? true : false; }
static void mus_poll(void) {}

music_module_t DG_music_module = {
    DEVICES, sizeof DEVICES / sizeof DEVICES[0], mus_init, mus_shutdown, mus_volume, mus_pause, mus_resume,
    mus_register, mus_unregister, mus_play, mus_stop, mus_playing, mus_poll,
};

// ---- controls ------------------------------------------------------------------------------------------------
// After Doom has read its config: WASD to walk and strafe, the mouse turns, left button fires, right opens.
// The arrows still turn (left/right) and run the menus.
void dg_controls(void) {
    key_up = 'w';
    key_down = 's';
    key_strafeleft = 'a';
    key_straferight = 'd';
    mousebfire = 0;
    mousebuse = 1;
    mousebstrafe = -1;
    mousebforward = -1;
}

// the mouse's movement since the last tick, as one event (sideways only: no walking by moving the mouse)
void dg_mouse(void) {
    int dx, buttons;
    if (!dgw_mouse_take(&dx, &buttons)) return;
    event_t ev;
    memset(&ev, 0, sizeof ev);
    ev.type = ev_mouse;
    ev.data1 = buttons;
    ev.data2 = dx;
    ev.data3 = 0;
    D_PostEvent(&ev);
}
