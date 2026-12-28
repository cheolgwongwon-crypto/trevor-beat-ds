/*
 * game.h - TREVOR BEAT DS: chiptune groovebox / step-sequencer state & logic
 *
 * Everything in game.c / gfx.c is plain C with no libnds dependency, so the
 * exact same files are compiled into the NDS ROM and into the host preview /
 * test harness (tools/preview.c).
 */
#ifndef TREVOR_BEAT_GAME_H
#define TREVOR_BEAT_GAME_H

#include <stdint.h>
#include "gfx.h"

/* key bits - identical layout to the NDS keypad register / libnds KEY_* */
#define GK_A      0x0001
#define GK_B      0x0002
#define GK_SELECT 0x0004
#define GK_START  0x0008
#define GK_RIGHT  0x0010
#define GK_LEFT   0x0020
#define GK_UP     0x0040
#define GK_DOWN   0x0080
#define GK_R      0x0100
#define GK_L      0x0200
#define GK_X      0x0400
#define GK_Y      0x0800

/* ---- sequencer dimensions / tempo ---- */
#define NUM_TRACKS   4
#define NUM_STEPS    16
#define NUM_PATTERNS 4
#define NUM_PRESETS  5
#define NUM_NOTES    8

#define BPM_MIN   40
#define BPM_MAX   240
#define BPM_TURBO 420

/* beat clock: one 16th-note step accumulates STEP_UNITS, each frame adds
 * effective_bpm * 4 (so at 60 fps, frames per step = 900 / bpm). */
#define STEP_UNITS 3600

#define MAX_TRIG 12
#define TOAST_MAX 28

enum { TRACK_KICK = 0, TRACK_SNARE, TRACK_HIHAT, TRACK_LEAD };

/* queued platform triggers: the first four kinds equal their track index */
enum {
    TRIG_KICK = 0,
    TRIG_SNARE,
    TRIG_HIHAT,
    TRIG_LEAD,
    TRIG_SFX
};

enum {
    SFX_CLICK = 0,
    SFX_OFF,
    SFX_MOVE,
    SFX_DENY,
    SFX_SAVE,
    SFX_LOAD,
    SFX_420,
    SFX_PAT,
    SFX_PRESET,
    SFX_PLAY,
    SFX_STOP
};

typedef struct {
    uint8_t kind;    /* TRIG_* */
    uint8_t note;    /* LEAD note index 0..7, or SFX id for TRIG_SFX */
    uint8_t accent;  /* 0/1 louder hit */
    uint8_t dur;     /* duration hint in frames */
} BeatTrigger;

typedef struct {
    uint16_t keys_down;
    uint16_t keys_held;
    uint8_t  touch;       /* 1 while the stylus is on the touch screen */
    uint8_t  touch_down;  /* 1 on the frame the stylus touches down */
    int      tx, ty;      /* touch coordinates 0..255, 0..191 */
} GameInput;

/* ---- cell byte: bit0 ON, bits1-3 note (0..7), bit4 ACCENT ---- */
#define CELL_ON(c)     ((c) & 1)
#define CELL_NOTE(c)   (((c) >> 1) & 7)
#define CELL_ACCENT(c) (((c) >> 4) & 1)

static inline uint8_t cell_make(int on, int note, int accent)
{
    return (uint8_t)((on ? 1 : 0) | ((note & 7) << 1) | ((accent ? 1 : 0) << 4));
}

/* ---- bottom touch layout (256x192 touch screen) ---- */
/* top strip */
#define BTN_PLAY_X       2
#define BTN_PLAY_Y       2
#define BTN_PLAY_W       46
#define BTN_PLAY_H       20

#define BTN_BPM_MINUS_X  50
#define BTN_BPM_MINUS_W  18
#define BPM_BOX_X        69
#define BPM_BOX_W        44

#define BTN_BPM_PLUS_X   114
#define BTN_BPM_PLUS_W   18

#define BTN_PAT_X0       133
#define BTN_PAT_Y        2
#define BTN_PAT_W        29
#define BTN_PAT_H        20
#define BTN_PAT_STRIDE   31

/* 4 x 16 step grid */
#define GRID_X0          32
#define GRID_Y0          34
#define CELL_W           12
#define CELL_H           26
#define CELL_GAP_X       2
#define CELL_GAP_Y       3

/* control rows below the grid */
#define CTRL_Y1          148
#define CTRL_Y2          170
#define CTRL_H           21

#define BTN_PRESET_X     2
#define BTN_PRESET_W     121
#define BTN_CLEAR_X      125
#define BTN_CLEAR_W      41
#define BTN_SAVE_X       167
#define BTN_SAVE_W       42
#define BTN_LOAD_X       210
#define BTN_LOAD_W       43

#define BTN_WAVE_X       2
#define BTN_WAVE_W       84
#define BTN_NOTE_X       87
#define BTN_NOTE_W       66
#define BTN_SOUND_X      154
#define BTN_SOUND_W      48
#define BTN_420_X        203
#define BTN_420_W        50

/* ---- save file format: "TRBT" v1, 282 bytes, CRC32 over bytes 12..281 ---- */
#define SAVE_FILE_NAME "trevor_beat.sav"
#define SAVE_TMP_NAME  "trevor_beat.tmp"
#define SAVE_VERSION   1
#define SAVE_FILE_SIZE 282

typedef struct {
    /* 4 patterns x 4 tracks x 16 steps (64 bytes per pattern) */
    uint8_t cells[NUM_PATTERNS][NUM_TRACKS][NUM_STEPS];

    /* transport / clock */
    int playing;
    int step_pos;      /* 0..15 step currently playing */
    int step_acc;      /* 0..STEP_UNITS-1 */

    /* sound settings */
    int cur_pattern;   /* 0..3 = A..D */
    int bpm;           /* normal BPM_MIN..BPM_MAX */
    int turbo;         /* 1 = 420 BPM GOLD TURBO */
    int turbo_unlocked;
    int wave;          /* 0..3 = duty 12/25/50/75 % */
    int preset;        /* 0..3 */
    int sound_on;

    /* edit cursor */
    int cur_track;     /* 0..3 */
    int cur_step;      /* 0..15 */

    /* visuals / feedback */
    int frame;
    int track_env[NUM_TRACKS];  /* 0..16 meter decay after a hit */
    int toast_t;
    char toast[TOAST_MAX];
    int bpm_hold_dir;
    int bpm_hold_t;
    int combo_latch;
    int unlock_flash;

    /* SD save state */
    int save_available;
    int save_dirty;
    int save_loaded;
    int save_request;
    int save_manual;
    int load_request;

    /* triggers queued for the platform audio layer this frame */
    BeatTrigger trig[MAX_TRIG];
    int trig_n;
} Game;

/* ---- core API ---- */
void game_init(Game *g);
void game_update(Game *g, const GameInput *in);
void game_render_top(const Game *g, uint16_t *fb);
void game_render_bottom(const Game *g, uint16_t *fb);

int  game_effective_bpm(const Game *g);
const char *game_preset_name(int idx);
const char *game_note_name(int idx);
const char *game_wave_name(int idx);
const char *game_track_name(int idx);

/* ---- SD-card save helpers (hardware-free, testable on the host) ---- */
void game_set_save_available(Game *g, int avail);
int  game_export_save(const Game *g, void *buf, int bufsize);
int  game_import_save(Game *g, const void *buf, int len);
uint32_t game_crc32(const void *data, int len);
void game_save_done(Game *g, int ok, int manual);
void game_load_done(Game *g, int ok);

#endif /* TREVOR_BEAT_GAME_H */
