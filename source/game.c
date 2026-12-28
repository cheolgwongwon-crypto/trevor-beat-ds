/*
 * game.c - TREVOR BEAT DS: chiptune groovebox / 16-step drum machine & synth
 *
 * Hardware-free core: the exact same file is compiled into the NDS ROM and
 * into the host preview / test harness (tools/preview.c).
 *   - 4 patterns (A-D) x 4 tracks (KICK / SNARE / HIHAT / LEAD) x 16 steps
 *   - frame-accurate tempo clock (no hardware timers!) at 60 fps:
 *       16th-note step length = 900 / BPM frames
 *   - 4 demo presets (MINT GROOVE / DERBY RUN / CHIP BOSS / EMPTY)
 *   - hidden GOLD "420 BPM" TURBO easter egg (set BPM to 42 and tap BPM box,
 *     or hold X+Y)
 *   - 282-byte "TRBT" v1 SD save with CRC32
 *   - v1.1 SONG MODE: "JUMP DASH (CLEAN)" plays the user's song as a clean
 *     3-voice mix (887 notes, v1.1.2 Clean Melody Edition) on the 6 PSG tone
 *     voice slots (song_jump_dash.h): 1 LEAD melody + 1 BASS anchor + 0..1 MID
 */
#include <stdint.h>
#include <stddef.h>
#include "game.h"
#include "song_jump_dash.h"

/* ============================================================ small utils */

static int imax(int a, int b) { return a > b ? a : b; }
static int iclamp(int v, int lo, int hi) { return v < lo ? lo : (v > hi ? hi : v); }
static int iabs(int v) { return v < 0 ? -v : v; }

static int isqrt_i(int v)
{
    int s = 0;
    if (v <= 0) return 0;
    while ((s + 1) * (s + 1) <= v) s++;
    return s;
}

/* horizontal inset of a rounded rectangle row (same geometry as gfx.c) */
static int rrect_inset(int dy, int h, int r)
{
    int d = dy;
    int a, rr, s, inset;
    if (dy >= h - r) d = h - 1 - dy;
    if (r <= 0 || d >= r) return 0;
    a = 2 * (r - d) - 1;
    rr = 4 * r * r - a * a;
    if (rr <= 0) return r;
    s = isqrt_i(rr);
    inset = r - (s + 1) / 2;
    return inset < 0 ? 0 : inset;
}

static int in_box(int tx, int ty, int x, int y, int w, int h)
{
    return tx >= x && tx < x + w && ty >= y && ty < y + h;
}

/* ============================================================ presets */

static const char *const PRESET_NAMES[NUM_PRESETS] = {
    "MINT GROOVE", "DERBY RUN", "CHIP BOSS", "JUMP DASH", "EMPTY"
};
static const char *const NOTE_NAMES[NUM_NOTES] = {
    "C4", "Eb4", "F4", "G4", "Bb4", "C5", "Eb5", "G5"
};
static const char *const WAVE_NAMES[4] = {
    "12% DUTY", "25% DUTY", "50% DUTY", "75% DUTY"
};
static const char *const TRACK_NAMES[NUM_TRACKS] = {
    "KICK", "SNARE", "HIHAT", "LEAD"
};

#define D16 "................"

/* rows are [pattern][track: KICK, SNARE, HIHAT, LEAD]; each 16 chars:
 *   drums: '.' off, 'x' on, 'X' accent
 *   lead : '.' off, '0'..'7' note index (C4 Eb4 F4 G4 Bb4 C5 Eb5 G5)       */
typedef struct {
    const char *name;
    int bpm;
    int wave;
    const char *rows[NUM_PATTERNS][NUM_TRACKS];
} PresetDef;

static const PresetDef PRESETS[NUM_PRESETS] = {
    {
        "MINT GROOVE", 120, 1,
        {
            { "x...x...x...x...", "....x.......x...", "x.x.X.x.x.x.X.x.", "5.4.3.2.3.4.5.3." },
            { "x..x..x...x..x..", "....x.......x...", "x.x.X.x.x.x.X.xx", "5.4.3.2.3.4.5.6." },
            { "x.......x.......", "....x.......x...", "..x...x...x...x.", "5.5.4.4.3.3.2.2." },
            { "x...x...x...x.x.", "....x.......x.xx", "xxxxxxxxxxxxxxxx", "5.4.5.4.5.6.5.7." }
        }
    },
    {
        "DERBY RUN", 140, 2,
        {
            { "x...x...x...x...", "..x...x...x...x.", "x.xxx.xxx.xxx.xx", "5.3.5.3.5.3.5.7." },
            { "x.x.x.x.x.x.x.x.", "..x.x.x...x.x.x.", "x.xxx.xxx.xxx.xx", "5.3.5.3.4.3.2.3." },
            { "x...x..xx...x...", "....x.......x...", "x.x.x.x.x.x.x.x.", "3.3.5.5.7.7.5.4." },
            { "x.xxx.xxx.xxx.xx", "..x...x...x...xx", "xxxxxxxxxxxxxxxx", "5.3.5.3.5.7.6.5." }
        }
    },
    {
        "CHIP BOSS", 160, 0,
        {
            { "x..x..x.x..x..x.", "....x.......x...", "x.x.x.x.x.x.x.x.", "0.2.3.5.3.2.3.5." },
            { "x.x.x.x.x.x.x.x.", "..x...x...x...x.", "xxxxxxxxxxxxxxxx", "5.4.5.7.5.4.3.2." },
            { "x...x...x...x...", "....x...x.x.x...", "x.x.x.x.x.x.x.x.", "0.1.2.3.4.5.6.7." },
            { "x.x.x.x.x.x.x.x.", "..x.x...x.x.x.xx", "xxxxxxxxxxxxxxxx", "7.6.5.4.3.2.1.0." }
        }
    },
    {
        /* Original arcade chiptune tribute preset inspired by the song title
         * and lyrics of "픽셀 속 점프 대시" (NOT a transcription of the audio).
         * 136 BPM, 50% square wave. Pattern A maps the FFT-extracted dominant
         * pitch contour F-F-F-F A-A D-D F-F D-D E-E D Bb onto the built-in
         * C-minor pentatonic scale: indices 6-6-6-6 7-7 5-5 6-6 5-5 6-6 5 4
         * (Eb5 / G5 / C5 / Bb4). */
        "JUMP DASH", 136, 2,
        {
            { "x..x..x.x..x..x.", "....x.......x...", "x.X.x.X.x.X.x.X.", "6666775566556654" },
            { "x.x..x.x.x.x..x.", "....x.......x...", "xxxxxxxxxxxxxxxx", "6677556655445577" },
            { "x...x...x...x...", "....x.......x...", "..x...x...x...x.", "4455667744556677" },
            { "x..x..x.x.x..xx.", "....x.......x.xx", "xxxxxxxxxxxxxxxx", "4455667755667777" }
        }
    },
    {
        "EMPTY", 120, 1,
        {
            { D16, D16, D16, D16 },
            { D16, D16, D16, D16 },
            { D16, D16, D16, D16 },
            { D16, D16, D16, D16 }
        }
    }
};

const char *game_preset_name(int idx)
{
    if (idx < 0 || idx >= NUM_PRESETS) idx = 0;
    return PRESET_NAMES[idx];
}
const char *game_note_name(int idx)
{
    if (idx < 0 || idx >= NUM_NOTES) idx = 0;
    return NOTE_NAMES[idx];
}
const char *game_wave_name(int idx)
{
    if (idx < 0 || idx >= 4) idx = 0;
    return WAVE_NAMES[idx];
}
const char *game_track_name(int idx)
{
    if (idx < 0 || idx >= NUM_TRACKS) idx = 0;
    return TRACK_NAMES[idx];
}

static void parse_row(uint8_t *dst, const char *s)
{
    int i;
    for (i = 0; i < NUM_STEPS; i++) {
        char c = s[i];
        if (c == 'x') dst[i] = cell_make(1, 0, 0);
        else if (c == 'X') dst[i] = cell_make(1, 0, 1);
        else if (c >= '0' && c <= '7') dst[i] = cell_make(1, c - '0', 0);
        else dst[i] = 0;
    }
}

static void apply_preset_data(Game *g, int idx)
{
    int p, t;
    if (idx < 0 || idx >= NUM_PRESETS) idx = 0;
    g->preset = idx;
    g->bpm = PRESETS[idx].bpm;
    g->wave = PRESETS[idx].wave;
    for (p = 0; p < NUM_PATTERNS; p++)
        for (t = 0; t < NUM_TRACKS; t++)
            parse_row(g->cells[p][t], PRESETS[idx].rows[p][t]);
}

/* ============================================================ state helpers */

int game_effective_bpm(const Game *g)
{
    return g->turbo ? BPM_TURBO : g->bpm;
}

static void set_toast(Game *g, const char *s)
{
    int i = 0;
    while (s[i] && i < TOAST_MAX - 1) { g->toast[i] = s[i]; i++; }
    g->toast[i] = 0;
    g->toast_t = 75;
}

static void queue_sfx(Game *g, int sfx)
{
    if (g->trig_n >= MAX_TRIG) return;
    g->trig[g->trig_n].kind = TRIG_SFX;
    g->trig[g->trig_n].note = (uint8_t)sfx;
    g->trig[g->trig_n].accent = 0;
    g->trig[g->trig_n].dur = 1;
    g->trig_n++;
}

static int step_frames(const Game *g)
{
    int eff = game_effective_bpm(g);
    int d = (900 + eff / 2) / eff;
    return iclamp(d, 2, 12);
}

static void queue_track(Game *g, int track, uint8_t cell, int dur)
{
    BeatTrigger *tr;
    if (g->trig_n >= MAX_TRIG) return;
    tr = &g->trig[g->trig_n++];
    tr->kind = (uint8_t)track;
    tr->note = CELL_NOTE(cell);
    tr->accent = CELL_ACCENT(cell);
    tr->dur = (uint8_t)dur;
}

static void preview_cell(Game *g, int track, uint8_t cell)
{
    int dur = step_frames(g);
    if (dur < 4) dur = 4;
    queue_track(g, track, cell, dur);
    g->track_env[track] = 14;
}

/* ============================================================ SONG MODE (v1.1) */

static const char *const SONG_GROUP_NAMES[3] = { "BASS", "MID", "LEAD" };
static const char *const MIDI_NOTE_NAMES[12] = {
    "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"
};

static void on_touch_down(Game *g, int tx, int ty);

int game_song_event_count(void) { return SONG_EVENT_COUNT; }
int game_song_total_frames(void) { return SONG_TOTAL_FRAMES; }
const char *game_song_title(void) { return SONG_JUMP_DASH_TITLE; }

const SongEvent *game_song_event(int idx)
{
    if (idx < 0 || idx >= SONG_EVENT_COUNT) return NULL;
    return &song_jump_dash_events[idx];
}

int game_song_group(int midi)
{
    if (midi < 52) return SONG_GROUP_BASS;   /* G1..D#3 */
    if (midi < 72) return SONG_GROUP_MID;    /* E3..B4   */
    return SONG_GROUP_LEAD;                  /* C5..D#6  */
}

/* 440 * 2^((midi-69)/12) using an integer table for A4..G#5 plus octave shifts,
 * clamped to the DS PSG's safe 64..8000 Hz window. */
uint16_t game_midi_freq(int midi)
{
    static const uint16_t base[12] = {
        440, 466, 494, 523, 554, 587, 622, 659, 698, 740, 784, 831
    };
    int n, oct, idx, f;
    if (midi < 0) midi = 0;
    if (midi > 127) midi = 127;
    n = midi - 69;
    oct = n / 12;
    if (n < 0 && (n % 12) != 0) oct--;
    idx = n - oct * 12;
    if (idx < 0) idx += 12;
    if (idx > 11) idx -= 12;
    f = base[idx];
    if (oct > 0) {
        int k;
        for (k = 0; k < oct && k < 6; k++) f *= 2;
    } else if (oct < 0) {
        int sh = -oct;
        if (sh > 10) sh = 10;
        f = (f + (1 << (sh - 1))) >> sh;
    }
    if (f < 64) f = 64;
    if (f > 8000) f = 8000;
    return (uint16_t)f;
}

void game_midi_name(int midi, char *buf)
{
    int idx, oct;
    if (midi < 0) midi = 0;
    if (midi > 127) midi = 127;
    idx = midi % 12;
    oct = midi / 12 - 1;
    str_copy(buf, MIDI_NOTE_NAMES[idx]);
    str_cat_int(buf, oct);
}

static void format_mmss(char *buf, int frames)
{
    int sec, m, s;
    if (frames < 0) frames = 0;
    sec = frames / 60;
    m = sec / 60;
    s = sec % 60;
    str_copy(buf, "");
    if (m < 10) str_cat(buf, "0");
    str_cat_int(buf, m);
    str_cat(buf, ":");
    if (s < 10) str_cat(buf, "0");
    str_cat_int(buf, s);
}

static void push_strig(Game *g, int kind, int slot, int midi, int vel, int dur)
{
    SongTrigger *tr;
    if (g->strig_n >= MAX_SONG_TRIG) return;
    tr = &g->strig[g->strig_n++];
    tr->kind = (uint8_t)kind;
    tr->slot = (uint8_t)slot;
    tr->midi = (uint8_t)midi;
    tr->vel = (uint8_t)vel;
    tr->dur = (uint16_t)dur;
}

static void song_kill_voices(Game *g, int queue_stop)
{
    int i;
    for (i = 0; i < SONG_VOICES; i++) {
        g->song_v[i].active = 0;
        g->song_voice_env[i] = 0;
    }
    g->song_eq[0] = 0;
    g->song_eq[1] = 0;
    g->song_eq[2] = 0;
    g->song_voices = 0;
    if (queue_stop) push_strig(g, STRIG_STOP, 0, 0, 0, 0);
}

/* SONG voice selection.  v1.1.2 "Clean Melody Edition": the generated table
 * is already arranged as at most 3 simultaneous voices (LEAD melody + BASS
 * anchor + optional loud MID harmony), so with 6 PSG tone slots there is
 * always a free slot and this 6-voice policy is only a safety net:
 *   - if all six channels are busy, the lowest pitch stays as BASS ANCHOR
 *   - of the rest the lowest (midi*2 + vel) score is dropped first
 *     (= highest & loudest melody notes kept).
 * Returns a slot 0..5 to (re)use, or -1 to skip the newcomer. */
static int song_pick_slot(Game *g, int midi, int vel)
{
    int i, free_slot = -1;
    int mids[SONG_VOICES + 1], vels[SONG_VOICES + 1];
    int anchor, drop = -1, drop_rank = 0;

    for (i = 0; i < SONG_VOICES; i++) {
        if (!g->song_v[i].active) {
            if (free_slot < 0) free_slot = i;
        }
        mids[i] = g->song_v[i].midi;
        vels[i] = g->song_v[i].vel;
    }
    if (free_slot >= 0) return free_slot;

    mids[SONG_VOICES] = midi;
    vels[SONG_VOICES] = vel;

    anchor = SONG_VOICES;
    for (i = 0; i < SONG_VOICES; i++) {
        if (mids[i] < mids[anchor] ||
            (mids[i] == mids[anchor] && vels[i] > vels[anchor]))
            anchor = i;
    }
    for (i = 0; i <= SONG_VOICES; i++) {
        int rank;
        if (i == anchor) continue;
        rank = mids[i] * 2 + vels[i];
        if (drop < 0 || rank < drop_rank) {
            drop = i;
            drop_rank = rank;
        }
    }
    if (drop < 0 || drop == SONG_VOICES) return -1;
    return drop;
}

static void song_start_note(Game *g, const SongEvent *ev)
{
    int slot = song_pick_slot(g, ev->midi, ev->vel);
    int dur = ev->dur;
    SongVoice *v;
    if (slot < 0) {
        g->song_notes_dropped++;
        return;
    }
    if (dur < 2) dur = 2;
    if (dur > 255) dur = 255;
    if (g->song_pos + dur > SONG_TOTAL_FRAMES) dur = SONG_TOTAL_FRAMES - g->song_pos;
    if (dur < 1) dur = 1;
    v = &g->song_v[slot];
    v->active = 1;
    v->midi = ev->midi;
    v->vel = ev->vel;
    v->start_pos = (uint16_t)g->song_pos;
    v->end_pos = (uint16_t)(g->song_pos + dur);
    g->song_notes_fired++;
    g->song_voice_env[slot] = 16;
    push_strig(g, STRIG_ON, slot, ev->midi, ev->vel, dur);
}

static void toggle_song_play(Game *g)
{
    if (g->song_playing) {
        g->song_playing = 0;
        song_kill_voices(g, 1);
        set_toast(g, "STOP");
        queue_sfx(g, SFX_STOP);
    } else {
        if (g->song_pos >= SONG_TOTAL_FRAMES) {
            g->song_pos = 0;
            g->song_next_ev = 0;
        }
        g->song_playing = 1;
        set_toast(g, "PLAY");
        queue_sfx(g, SFX_PLAY);
    }
}

static void song_restart(Game *g)
{
    g->song_pos = 0;
    g->song_next_ev = 0;
    song_kill_voices(g, 1);
    g->song_playing = 1;
    set_toast(g, "RESTART");
    queue_sfx(g, SFX_PAT);
}

static void toggle_song_loop(Game *g)
{
    g->song_loop = g->song_loop ? 0 : 1;
    set_toast(g, g->song_loop ? "LOOP ON" : "LOOP OFF");
    queue_sfx(g, SFX_CLICK);
}

static void song_seek(Game *g, int frame)
{
    int lo = 0, hi = SONG_EVENT_COUNT;
    if (frame < 0) frame = 0;
    if (frame > SONG_TOTAL_FRAMES - 1) frame = SONG_TOTAL_FRAMES - 1;
    g->song_pos = frame;
    while (lo < hi) {
        int mid = (lo + hi) / 2;
        if ((int)song_jump_dash_events[mid].frame < frame) lo = mid + 1;
        else hi = mid;
    }
    g->song_next_ev = lo;
    song_kill_voices(g, 1);
    set_toast(g, "SEEK");
    queue_sfx(g, SFX_MOVE);
}

static void enter_song_mode(Game *g)
{
    if (g->playing) {
        /* the sequencer goes quiet while the full song plays */
        g->playing = 0;
        g->step_pos = 0;
        g->step_acc = 0;
    }
    g->bpm_hold_dir = 0;
    g->bpm_hold_t = 0;
    g->song_mode = 1;
    g->song_pos = 0;
    g->song_next_ev = 0;
    g->song_playing = 1;
    g->song_notes_fired = 0;
    g->song_notes_dropped = 0;
    song_kill_voices(g, 1);
    set_toast(g, "FULL SONG!!");
    queue_sfx(g, SFX_PLAY);
}

static void exit_song_mode(Game *g)
{
    g->song_playing = 0;
    g->song_mode = 0;
    g->song_pos = 0;
    g->song_next_ev = 0;
    song_kill_voices(g, 1);
    set_toast(g, "SEQUENCER");
    queue_sfx(g, SFX_STOP);
}

static void toggle_song_mode(Game *g)
{
    if (g->song_mode) exit_song_mode(g);
    else enter_song_mode(g);
}

static void song_update(Game *g)
{
    int i;
    int tgt[3] = { 0, 0, 0 };

    for (i = 0; i < SONG_VOICES; i++)
        if (g->song_voice_env[i] > 0) g->song_voice_env[i]--;
    for (i = 0; i < 3; i++)
        if (g->song_eq[i] > 0) g->song_eq[i]--;

    if (g->song_playing) {
        g->song_pos++;
        if (g->song_pos >= SONG_TOTAL_FRAMES) {
            if (g->song_loop) {
                g->song_pos = 0;
                g->song_next_ev = 0;
                song_kill_voices(g, 1);
            } else {
                g->song_pos = SONG_TOTAL_FRAMES;
                g->song_playing = 0;
                song_kill_voices(g, 1);
                set_toast(g, "SONG END");
                queue_sfx(g, SFX_STOP);
            }
        }
        if (g->song_playing) {
            /* release the voices whose note has finished */
            for (i = 0; i < SONG_VOICES; i++) {
                SongVoice *v = &g->song_v[i];
                if (v->active && (int)v->end_pos <= g->song_pos) {
                    v->active = 0;
                    push_strig(g, STRIG_OFF, i, 0, 0, 0);
                }
            }
            /* fire every note whose onset frame has arrived */
            while (g->song_next_ev < SONG_EVENT_COUNT &&
                   (int)song_jump_dash_events[g->song_next_ev].frame <= g->song_pos) {
                song_start_note(g, &song_jump_dash_events[g->song_next_ev]);
                g->song_next_ev++;
            }
        }
    }

    /* live meters follow the voices that are actually sounding */
    g->song_voices = 0;
    for (i = 0; i < SONG_VOICES; i++) {
        const SongVoice *v = &g->song_v[i];
        int grp, e;
        if (!v->active) continue;
        g->song_voices++;
        grp = game_song_group(v->midi);
        e = 5 + (v->vel / 14);
        tgt[grp] += e;
    }
    for (i = 0; i < 3; i++) {
        if (tgt[i] > 16) tgt[i] = 16;
        if (tgt[i] > g->song_eq[i]) g->song_eq[i] = tgt[i];
    }
}

static void song_clamp(Game *g)
{
    int i;
    if (g->song_pos < 0) g->song_pos = 0;
    if (g->song_pos > SONG_TOTAL_FRAMES) g->song_pos = SONG_TOTAL_FRAMES;
    if (g->song_next_ev < 0 || g->song_next_ev > SONG_EVENT_COUNT) g->song_next_ev = 0;
    if (g->song_loop < 0 || g->song_loop > 1) g->song_loop = 0;
    if (g->song_mode < 0 || g->song_mode > 1) g->song_mode = 0;
    if (g->song_playing < 0 || g->song_playing > 1) g->song_playing = 0;
    g->song_voices = 0;
    for (i = 0; i < SONG_VOICES; i++) {
        if (g->song_v[i].active) g->song_voices++;
        if (g->song_voice_env[i] < 0) g->song_voice_env[i] = 0;
        if (g->song_voice_env[i] > 16) g->song_voice_env[i] = 16;
    }
    for (i = 0; i < 3; i++) {
        if (g->song_eq[i] < 0) g->song_eq[i] = 0;
        if (g->song_eq[i] > 16) g->song_eq[i] = 16;
    }
}

static void song_handle_input(Game *g, const GameInput *in)
{
    uint16_t kd = in->keys_down;
    if ((kd & (GK_L | GK_R)) == (GK_L | GK_R)) { toggle_song_mode(g); return; }
    if (kd & GK_START) toggle_song_play(g);
    if (in->touch_down) on_touch_down(g, in->tx, in->ty);
}

int game_song_voice_segs(const Game *g, int slot)
{
    const SongVoice *v;
    int rem, total, lvl;
    if (slot < 0 || slot >= SONG_VOICES) return 0;
    v = &g->song_v[slot];
    if (!v->active) return 0;
    total = (int)v->end_pos - (int)v->start_pos;
    rem = (int)v->end_pos - g->song_pos;
    if (total <= 0) return 7;
    if (rem < 0) rem = 0;
    if (rem > total) rem = total;
    lvl = (rem * 16) / total;
    if (lvl < 1) lvl = 1;
    return (lvl * 7 + 15) / 16;   /* active voice always shows at least 1 segment */
}

static void trigger_step(Game *g, int step)
{
    int t;
    int dur = step_frames(g);
    for (t = 0; t < NUM_TRACKS; t++) {
        uint8_t c = g->cells[g->cur_pattern][t][step];
        if (!CELL_ON(c)) continue;
        queue_track(g, t, c, dur);
        g->track_env[t] = 16;
    }
}

static void toggle_play(Game *g)
{
    if (g->playing) {
        g->playing = 0;
        g->step_pos = 0;
        g->step_acc = 0;
        set_toast(g, "STOP");
        queue_sfx(g, SFX_STOP);
    } else {
        g->playing = 1;
        g->step_pos = 0;
        g->step_acc = 0;
        trigger_step(g, 0);
        set_toast(g, "PLAY");
        queue_sfx(g, SFX_PLAY);
    }
}

static void toggle_turbo(Game *g)
{
    if (g->turbo) {
        g->turbo = 0;
        set_toast(g, "BPM BACK");
        queue_sfx(g, SFX_STOP);
    } else {
        g->turbo = 1;
        g->turbo_unlocked = 1;
        g->unlock_flash = 60;
        g->save_dirty = 1;
        set_toast(g, "420 BPM!!");
        queue_sfx(g, SFX_420);
    }
}

static void adjust_bpm(Game *g, int delta)
{
    int old;
    if (g->turbo) {
        g->turbo = 0;
        set_toast(g, "NORMAL BPM");
    }
    old = g->bpm;
    g->bpm += delta;
    if (g->bpm < BPM_MIN) g->bpm = BPM_MIN;
    if (g->bpm > BPM_MAX) g->bpm = BPM_MAX;
    if (g->bpm != old) {
        g->save_dirty = 1;
        if (g->bpm == 42) set_toast(g, "42?? TAP BPM!");
    }
    queue_sfx(g, SFX_MOVE);
}

static void on_bpm_box(Game *g)
{
    if (g->turbo) {
        toggle_turbo(g);
    } else if (g->bpm == 42 || g->turbo_unlocked) {
        toggle_turbo(g);
    } else {
        set_toast(g, "TRY BPM 42!");
        queue_sfx(g, SFX_DENY);
    }
}

static void toggle_cell(Game *g, int t, int s)
{
    uint8_t c = g->cells[g->cur_pattern][t][s];
    if (CELL_ON(c)) {
        g->cells[g->cur_pattern][t][s] = cell_make(0, CELL_NOTE(c), CELL_ACCENT(c));
        g->save_dirty = 1;
        queue_sfx(g, SFX_OFF);
    } else {
        c = cell_make(1, CELL_NOTE(c), CELL_ACCENT(c));
        g->cells[g->cur_pattern][t][s] = c;
        g->save_dirty = 1;
        preview_cell(g, t, c);
    }
}

static void cycle_note(Game *g)
{
    int t = g->cur_track, s = g->cur_step;
    uint8_t c = g->cells[g->cur_pattern][t][s];
    int n = (CELL_NOTE(c) + 1) & 7;
    char buf[SBUF_CAP];
    g->cells[g->cur_pattern][t][s] = cell_make(CELL_ON(c), n, CELL_ACCENT(c));
    g->save_dirty = 1;
    preview_cell(g, t, cell_make(1, n, CELL_ACCENT(c)));
    str_copy(buf, "NOTE ");
    str_cat(buf, game_note_name(n));
    set_toast(g, buf);
}

static void toggle_accent(Game *g)
{
    int t = g->cur_track, s = g->cur_step;
    uint8_t c = g->cells[g->cur_pattern][t][s];
    int acc = CELL_ACCENT(c) ? 0 : 1;
    g->cells[g->cur_pattern][t][s] = cell_make(CELL_ON(c), CELL_NOTE(c), acc);
    g->save_dirty = 1;
    preview_cell(g, t, cell_make(1, CELL_NOTE(c), acc));
    set_toast(g, acc ? "ACCENT ON" : "ACCENT OFF");
}

static void note_button(Game *g)
{
    g->cur_track = TRACK_LEAD;
    cycle_note(g);
}

static void set_pattern(Game *g, int p)
{
    char buf[SBUF_CAP];
    p = ((p % NUM_PATTERNS) + NUM_PATTERNS) % NUM_PATTERNS;
    g->cur_pattern = p;
    g->save_dirty = 1;
    str_copy(buf, "PATTERN ");
    {
        char l[2];
        l[0] = (char)('A' + p);
        l[1] = 0;
        str_cat(buf, l);
    }
    set_toast(g, buf);
    queue_sfx(g, SFX_PAT);
}

static void load_preset(Game *g, int idx)
{
    char buf[SBUF_CAP];
    idx = ((idx % NUM_PRESETS) + NUM_PRESETS) % NUM_PRESETS;
    apply_preset_data(g, idx);
    g->turbo = 0;
    g->cur_pattern = 0;
    if (g->playing) {
        g->step_pos = 0;
        g->step_acc = 0;
    }
    g->save_dirty = 1;
    str_copy(buf, "LOADED ");
    str_cat(buf, game_preset_name(idx));
    set_toast(g, buf);
    queue_sfx(g, SFX_PRESET);
}

static void cycle_preset(Game *g)
{
    load_preset(g, g->preset + 1);
}

static void clear_pattern(Game *g)
{
    int t, s;
    for (t = 0; t < NUM_TRACKS; t++)
        for (s = 0; s < NUM_STEPS; s++)
            g->cells[g->cur_pattern][t][s] = 0;
    g->save_dirty = 1;
    set_toast(g, "CLEARED");
    queue_sfx(g, SFX_OFF);
}

static void cycle_wave(Game *g)
{
    char buf[SBUF_CAP];
    g->wave = (g->wave + 1) & 3;
    g->save_dirty = 1;
    str_copy(buf, "WAVE ");
    str_cat(buf, game_wave_name(g->wave));
    set_toast(g, buf);
    queue_sfx(g, SFX_MOVE);
}

static void toggle_sound(Game *g)
{
    g->sound_on = g->sound_on ? 0 : 1;
    set_toast(g, g->sound_on ? "SOUND ON" : "MUTED");
    if (g->sound_on) queue_sfx(g, SFX_CLICK);
}

static void request_save(Game *g)
{
    if (!g->save_available) {
        set_toast(g, "NO SD CARD");
        queue_sfx(g, SFX_DENY);
        return;
    }
    g->save_request = 1;
    g->save_manual = 1;
    queue_sfx(g, SFX_CLICK);
}

static void request_load(Game *g)
{
    if (!g->save_available) {
        set_toast(g, "NO SD CARD");
        queue_sfx(g, SFX_DENY);
        return;
    }
    g->load_request = 1;
    queue_sfx(g, SFX_CLICK);
}

static void on_420_button(Game *g)
{
    if (!g->turbo_unlocked) {
        set_toast(g, "LOCKED? TRY BPM 42");
        queue_sfx(g, SFX_DENY);
        return;
    }
    toggle_turbo(g);
}

/* touch press on the bottom screen; BPM -/+ are handled by update_bpm_hold */
static void on_touch_down(Game *g, int tx, int ty)
{
    int i, t, s;

    /* ---- SONG page (v1.1): its own toolbar, timeline seek and voice strips ---- */
    if (g->song_mode) {
        if (in_box(tx, ty, BTN_PLAY_X, BTN_PLAY_Y, BTN_PLAY_W, BTN_PLAY_H)) { toggle_song_play(g); return; }
        if (in_box(tx, ty, SG_RESTART_X, SG_TOP_Y, SG_RESTART_W, SG_TOP_H)) { song_restart(g); return; }
        if (in_box(tx, ty, SG_LOOP_X, SG_TOP_Y, SG_LOOP_W, SG_TOP_H)) { toggle_song_loop(g); return; }
        if (in_box(tx, ty, SG_SOUND_X, SG_TOP_Y, SG_SOUND_W, SG_TOP_H)) { toggle_sound(g); return; }
        if (in_box(tx, ty, SG_EXIT_X, SG_TOP_Y, SG_EXIT_W, SG_TOP_H)) { exit_song_mode(g); return; }
        if (in_box(tx, ty, SG_BAR_X, SG_BAR_Y, SG_BAR_W, SG_BAR_H)) {
            int frame = ((tx - SG_BAR_X) * SONG_TOTAL_FRAMES) / SG_BAR_W;
            song_seek(g, frame);
            return;
        }
        return;   /* the sequencer grid is locked while the song page is up */
    }

    /* top strip */
    if (in_box(tx, ty, BTN_PLAY_X, BTN_PLAY_Y, BTN_PLAY_W, BTN_PLAY_H)) { toggle_play(g); return; }
    if (in_box(tx, ty, BPM_BOX_X, BTN_PLAY_Y, BPM_BOX_W, BTN_PLAY_H)) { on_bpm_box(g); return; }
    for (i = 0; i < NUM_PATTERNS; i++) {
        if (in_box(tx, ty, BTN_PAT_X0 + i * BTN_PAT_STRIDE, BTN_PAT_Y, BTN_PAT_W, BTN_PAT_H)) {
            set_pattern(g, i);
            return;
        }
    }

    /* 4 x 16 grid */
    if (tx >= GRID_X0 && ty >= GRID_Y0 && ty < GRID_Y0 + NUM_TRACKS * (CELL_H + CELL_GAP_Y)) {
        for (t = 0; t < NUM_TRACKS; t++) {
            int ry = GRID_Y0 + t * (CELL_H + CELL_GAP_Y);
            if (ty >= ry && ty < ry + CELL_H) {
                for (s = 0; s < NUM_STEPS; s++) {
                    int rx = GRID_X0 + s * (CELL_W + CELL_GAP_X);
                    if (tx >= rx && tx < rx + CELL_W) {
                        g->cur_track = t;
                        g->cur_step = s;
                        toggle_cell(g, t, s);
                        return;
                    }
                }
                return;
            }
        }
        return;
    }

    /* control row 1 */
    if (in_box(tx, ty, BTN_PRESET_X, CTRL_Y1, BTN_PRESET_W, CTRL_H)) { cycle_preset(g); return; }
    if (in_box(tx, ty, BTN_CLEAR_X, CTRL_Y1, BTN_CLEAR_W, CTRL_H)) { clear_pattern(g); return; }
    if (in_box(tx, ty, BTN_SAVE_X, CTRL_Y1, BTN_SAVE_W, CTRL_H)) { request_save(g); return; }
    if (in_box(tx, ty, BTN_LOAD_X, CTRL_Y1, BTN_LOAD_W, CTRL_H)) { request_load(g); return; }
    if (in_box(tx, ty, BTN_SONG_X, BTN_SONG_Y, BTN_SONG_W, BTN_SONG_H)) { enter_song_mode(g); return; }

    /* control row 2 */
    if (in_box(tx, ty, BTN_WAVE_X, CTRL_Y2, BTN_WAVE_W, CTRL_H)) { cycle_wave(g); return; }
    if (in_box(tx, ty, BTN_NOTE_X, CTRL_Y2, BTN_NOTE_W, CTRL_H)) { note_button(g); return; }
    if (in_box(tx, ty, BTN_SOUND_X, CTRL_Y2, BTN_SOUND_W, CTRL_H)) { toggle_sound(g); return; }
    if (in_box(tx, ty, BTN_420_X, CTRL_Y2, BTN_420_W, CTRL_H)) { on_420_button(g); return; }
}

static void update_bpm_hold(Game *g, const GameInput *in)
{
    int dir = 0;
    if (in->touch && in_box(in->tx, in->ty, BTN_BPM_MINUS_X, BTN_PLAY_Y, BTN_BPM_MINUS_W, BTN_PLAY_H)) dir = -1;
    else if (in->touch && in_box(in->tx, in->ty, BTN_BPM_PLUS_X, BTN_PLAY_Y, BTN_BPM_PLUS_W, BTN_PLAY_H)) dir = 1;
    if (in->keys_held & GK_X) dir = -1;
    if (in->keys_held & GK_Y) dir = 1;

    if (dir != 0) {
        if (g->bpm_hold_dir != dir) {
            g->bpm_hold_dir = dir;
            g->bpm_hold_t = 0;
            adjust_bpm(g, dir);
        } else {
            g->bpm_hold_t++;
            if (g->bpm_hold_t >= 18 && ((g->bpm_hold_t - 18) % 3) == 0)
                adjust_bpm(g, dir);
        }
    } else {
        g->bpm_hold_dir = 0;
        g->bpm_hold_t = 0;
    }
}

/* ============================================================ init / update */

void game_init(Game *g)
{
    int i;
    uint8_t *p = (uint8_t *)g;
    for (i = 0; i < (int)sizeof(*g); i++) p[i] = 0;
    g->bpm = 120;
    g->wave = 1;
    g->sound_on = 1;
    g->cur_pattern = 0;
    g->cur_track = 0;
    g->cur_step = 0;
    g->song_loop = 1;          /* SONG mode loops by default */
    apply_preset_data(g, 0);
    g->preset = 0;
}

void game_update(Game *g, const GameInput *in)
{
    int i;

    g->trig_n = 0;
    g->strig_n = 0;
    g->frame++;

    if (g->toast_t > 0) g->toast_t--;
    if (g->unlock_flash > 0) g->unlock_flash--;
    for (i = 0; i < NUM_TRACKS; i++) {
        if (g->track_env[i] > 0) g->track_env[i]--;
    }

    /* ---- SONG page (v1.1): full MIDI transport owns the frame ---- */
    if (g->song_mode) {
        song_update(g);
        song_handle_input(g, in);
        song_clamp(g);
        return;
    }

    /* frame-accurate beat clock: each frame adds bpm*4, one step = 3600 */
    if (g->playing) {
        int eff = game_effective_bpm(g);
        g->step_acc += eff * 4;
        while (g->step_acc >= STEP_UNITS) {
            g->step_acc -= STEP_UNITS;
            g->step_pos++;
            if (g->step_pos >= NUM_STEPS) g->step_pos = 0;
            trigger_step(g, g->step_pos);
        }
    }

    /* D-pad cursor (wraps) */
    if (in->keys_down & GK_LEFT) {
        g->cur_step = (g->cur_step + NUM_STEPS - 1) % NUM_STEPS;
        queue_sfx(g, SFX_MOVE);
    }
    if (in->keys_down & GK_RIGHT) {
        g->cur_step = (g->cur_step + 1) % NUM_STEPS;
        queue_sfx(g, SFX_MOVE);
    }
    if (in->keys_down & GK_UP) {
        g->cur_track = (g->cur_track + NUM_TRACKS - 1) % NUM_TRACKS;
        queue_sfx(g, SFX_MOVE);
    }
    if (in->keys_down & GK_DOWN) {
        g->cur_track = (g->cur_track + 1) % NUM_TRACKS;
        queue_sfx(g, SFX_MOVE);
    }

    if (in->keys_down & GK_A) toggle_cell(g, g->cur_track, g->cur_step);
    if (in->keys_down & GK_B) {
        if (g->cur_track == TRACK_LEAD) cycle_note(g);
        else toggle_accent(g);
    }
    if (in->keys_down & GK_START) toggle_play(g);
    if ((in->keys_down & (GK_L | GK_R)) == (GK_L | GK_R)) {
        /* L+R together = enter the full-MIDI SONG player (v1.1) */
        enter_song_mode(g);
    } else {
        if (in->keys_down & GK_L) set_pattern(g, g->cur_pattern + NUM_PATTERNS - 1);
        if (in->keys_down & GK_R) set_pattern(g, g->cur_pattern + 1);
    }
    if (in->keys_down & GK_SELECT) cycle_preset(g);

    /* X/Y = BPM -/+ (hold to repeat); X+Y together toggles 420 TURBO */
    {
        int both = ((in->keys_held & GK_X) && (in->keys_held & GK_Y));
        if (both) {
            if (!g->combo_latch) {
                g->combo_latch = 1;
                toggle_turbo(g);
            }
            g->bpm_hold_dir = 0;
            g->bpm_hold_t = 0;
        } else {
            g->combo_latch = 0;
            update_bpm_hold(g, in);
        }
    }

    if (in->touch_down) on_touch_down(g, in->tx, in->ty);

    /* keep every field inside its valid range no matter what happened */
    if (g->song_pos < 0) g->song_pos = 0;
    if (g->song_pos > SONG_TOTAL_FRAMES) g->song_pos = SONG_TOTAL_FRAMES;
    if (g->song_next_ev < 0 || g->song_next_ev > SONG_EVENT_COUNT) g->song_next_ev = 0;
    if (g->bpm < BPM_MIN) g->bpm = BPM_MIN;
    if (g->bpm > BPM_MAX) g->bpm = BPM_MAX;
    if (g->cur_pattern < 0 || g->cur_pattern >= NUM_PATTERNS) g->cur_pattern = 0;
    if (g->cur_track < 0 || g->cur_track >= NUM_TRACKS) g->cur_track = 0;
    if (g->cur_step < 0 || g->cur_step >= NUM_STEPS) g->cur_step = 0;
    if (g->wave < 0 || g->wave >= 4) g->wave = 0;
    if (g->preset < 0 || g->preset >= NUM_PRESETS) g->preset = 0;
    if (g->step_pos < 0 || g->step_pos >= NUM_STEPS) g->step_pos = 0;
    if (g->step_acc < 0 || g->step_acc >= STEP_UNITS) g->step_acc = 0;
}

/* ============================================================ SD save format */

static uint16_t rd16le(const uint8_t *p) { return (uint16_t)(p[0] | ((uint16_t)p[1] << 8)); }
static uint32_t rd32le(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static void wr16le(uint8_t *p, uint16_t v) { p[0] = (uint8_t)(v & 0xFF); p[1] = (uint8_t)(v >> 8); }
static void wr32le(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xFF);
    p[1] = (uint8_t)((v >> 8) & 0xFF);
    p[2] = (uint8_t)((v >> 16) & 0xFF);
    p[3] = (uint8_t)((v >> 24) & 0xFF);
}

uint32_t game_crc32(const void *data, int len)
{
    const uint8_t *p = (const uint8_t *)data;
    uint32_t crc = 0xFFFFFFFFu;
    int i;
    for (i = 0; i < len; i++) {
        int k;
        crc ^= p[i];
        for (k = 0; k < 8; k++)
            crc = (crc & 1u) ? (crc >> 1) ^ 0xEDB88320u : (crc >> 1);
    }
    return ~crc;
}

void game_set_save_available(Game *g, int avail)
{
    g->save_available = avail ? 1 : 0;
    if (!avail) set_toast(g, "NO SD - RAM MODE");
}

int game_export_save(const Game *g, void *buf, int bufsize)
{
    uint8_t *p = (uint8_t *)buf;
    int pos, pat, t, s, i;
    if (!g || !buf || bufsize < SAVE_FILE_SIZE) return 0;
    for (i = 0; i < SAVE_FILE_SIZE; i++) p[i] = 0;

    p[0] = 'T'; p[1] = 'R'; p[2] = 'B'; p[3] = 'T';
    wr16le(p + 4, SAVE_VERSION);
    wr16le(p + 6, SAVE_FILE_SIZE);

    pos = 16;
    for (pat = 0; pat < NUM_PATTERNS; pat++)
        for (t = 0; t < NUM_TRACKS; t++)
            for (s = 0; s < NUM_STEPS; s++)
                p[pos++] = g->cells[pat][t][s];
    wr16le(p + pos, (uint16_t)g->bpm); pos += 2;
    p[pos++] = (uint8_t)g->wave;
    p[pos++] = (uint8_t)g->cur_pattern;
    p[pos++] = (uint8_t)g->turbo_unlocked;
    p[pos++] = (uint8_t)g->cur_track;
    p[pos++] = (uint8_t)g->cur_step;
    p[pos++] = (uint8_t)g->sound_on;
    p[pos++] = (uint8_t)g->preset;
    p[pos++] = 0;

    if (pos != SAVE_FILE_SIZE) return 0;
    wr32le(p + 8, game_crc32(p + 12, SAVE_FILE_SIZE - 12));
    return SAVE_FILE_SIZE;
}

int game_import_save(Game *g, const void *buf, int len)
{
    const uint8_t *p = (const uint8_t *)buf;
    int pos, pat, t, s, bpm, wave, pat_cur, unlocked, track, step, sound, preset;
    if (!g || !buf || len != SAVE_FILE_SIZE) return 0;
    if (p[0] != 'T' || p[1] != 'R' || p[2] != 'B' || p[3] != 'T') return 0;
    if (rd16le(p + 4) != SAVE_VERSION) return 0;
    if (rd16le(p + 6) != SAVE_FILE_SIZE) return 0;
    if (rd32le(p + 8) != game_crc32(p + 12, SAVE_FILE_SIZE - 12)) return 0;

    pos = 16;
    /* validate the cell bytes before touching the live state */
    for (pat = 0; pat < NUM_PATTERNS; pat++)
        for (t = 0; t < NUM_TRACKS; t++)
            for (s = 0; s < NUM_STEPS; s++) {
                uint8_t c = p[pos++];
                if (c & 0xE0) return 0; /* reserved bits must be zero */
            }
    bpm = rd16le(p + pos); pos += 2;
    wave = p[pos++];
    pat_cur = p[pos++];
    unlocked = p[pos++];
    track = p[pos++];
    step = p[pos++];
    sound = p[pos++];
    preset = p[pos++];
    pos++; /* reserved */
    if (pos != SAVE_FILE_SIZE) return 0;

    if (bpm < BPM_MIN || bpm > BPM_MAX) return 0;
    if (wave < 0 || wave >= 4) return 0;
    if (pat_cur < 0 || pat_cur >= NUM_PATTERNS) return 0;
    if (unlocked != 0 && unlocked != 1) return 0;
    if (track < 0 || track >= NUM_TRACKS) return 0;
    if (step < 0 || step >= NUM_STEPS) return 0;
    if (sound != 0 && sound != 1) return 0;
    if (preset < 0 || preset >= NUM_PRESETS) return 0;

    pos = 16;
    for (pat = 0; pat < NUM_PATTERNS; pat++)
        for (t = 0; t < NUM_TRACKS; t++)
            for (s = 0; s < NUM_STEPS; s++)
                g->cells[pat][t][s] = p[pos++];

    g->bpm = bpm;
    g->wave = wave;
    g->cur_pattern = pat_cur;
    g->turbo_unlocked = unlocked;
    g->turbo = 0;
    g->cur_track = track;
    g->cur_step = step;
    g->sound_on = sound;
    g->preset = preset;
    g->playing = 0;
    g->step_pos = 0;
    g->step_acc = 0;
    g->song_playing = 0;
    g->song_mode = 0;
    g->song_pos = 0;
    g->song_next_ev = 0;
    song_kill_voices(g, 1);
    g->save_loaded = 1;
    g->save_dirty = 0;
    g->save_request = 0;
    g->save_manual = 0;
    g->load_request = 0;
    set_toast(g, "LOADED!");
    queue_sfx(g, SFX_LOAD);
    return 1;
}

void game_save_done(Game *g, int ok, int manual)
{
    (void)manual;
    g->save_request = 0;
    g->save_manual = 0;
    if (ok) {
        g->save_dirty = 0;
        set_toast(g, "SAVED!");
        queue_sfx(g, SFX_SAVE);
    } else {
        set_toast(g, "SAVE FAILED");
        queue_sfx(g, SFX_DENY);
    }
}

void game_load_done(Game *g, int ok)
{
    g->load_request = 0;
    if (!ok) {
        set_toast(g, "NO SAVE");
        queue_sfx(g, SFX_DENY);
    }
}

/* ============================================================ colours */

static const uint16_t TRACK_BODY[4] = {
    PIX15(31, 13, 7), PIX15(31, 9, 21), PIX15(6, 21, 31), PIX15(9, 28, 22)
};
static const uint16_t TRACK_HI[4] = {
    PIX15(31, 24, 16), PIX15(31, 22, 30), PIX15(21, 31, 31), PIX15(23, 31, 29)
};
static const uint16_t TRACK_DARK[4] = {
    PIX15(17, 7, 4), PIX15(17, 5, 12), PIX15(4, 12, 19), PIX15(4, 15, 12)
};

/* SONG mode register colours: BASS (blue) / MID (violet) / LEAD (mint) */
static const uint16_t SONG_REG_BODY[3] = {
    PIX15(8, 18, 31), PIX15(20, 13, 31), PIX15(9, 28, 22)
};
static const uint16_t SONG_REG_HI[3] = {
    PIX15(22, 30, 31), PIX15(31, 26, 31), PIX15(23, 31, 29)
};

typedef struct {
    uint16_t bg0, bg1, panel, panel2, line, line_hi;
    uint16_t accent, accent_hi, accent_dim, accent_dark;
    uint16_t text, dim, white;
    uint16_t gold, gold_hi, gold_dim;
    uint16_t trev_hi, trev_body, trev_lo, trev_line, trev_gloss;
    uint16_t phone_hi, phone_body, phone_line;
    uint16_t eye, blush, mouth, tongue;
    uint16_t meter_off, coral;
} TopPal;

static const TopPal TOP_MINT = {
    .bg0 = PIX15(2, 4, 7), .bg1 = PIX15(3, 7, 10),
    .panel = PIX15(4, 7, 11), .panel2 = PIX15(5, 9, 14),
    .line = PIX15(6, 11, 16), .line_hi = PIX15(10, 18, 24),
    .accent = PIX15(7, 27, 23), .accent_hi = PIX15(19, 31, 29),
    .accent_dim = PIX15(3, 15, 13), .accent_dark = PIX15(2, 8, 7),
    .text = PIX15(31, 31, 31), .dim = PIX15(15, 21, 29),
    .white = PIX15(31, 31, 31),
    .gold = PIX15(31, 25, 6), .gold_hi = PIX15(31, 30, 16), .gold_dim = PIX15(18, 12, 3),
    .trev_hi = PIX15(7, 27, 23), .trev_body = PIX15(3, 22, 19),
    .trev_lo = PIX15(2, 17, 15), .trev_line = PIX15(2, 15, 13),
    .trev_gloss = PIX15(19, 31, 29),
    .phone_hi = PIX15(17, 19, 28), .phone_body = PIX15(9, 11, 19),
    .phone_line = PIX15(3, 4, 8),
    .eye = PIX15(2, 4, 5), .blush = PIX15(23, 15, 19),
    .mouth = PIX15(1, 8, 7), .tongue = PIX15(31, 15, 19),
    .meter_off = PIX15(3, 5, 9), .coral = PIX15(31, 8, 8)
};

static const TopPal TOP_GOLD = {
    .bg0 = PIX15(8, 5, 2), .bg1 = PIX15(12, 8, 3),
    .panel = PIX15(17, 12, 4), .panel2 = PIX15(22, 15, 5),
    .line = PIX15(24, 17, 6), .line_hi = PIX15(30, 22, 8),
    .accent = PIX15(31, 25, 6), .accent_hi = PIX15(31, 30, 16),
    .accent_dim = PIX15(18, 12, 3), .accent_dark = PIX15(8, 5, 2),
    .text = PIX15(31, 30, 25), .dim = PIX15(24, 19, 9),
    .white = PIX15(31, 31, 26),
    .gold = PIX15(31, 25, 6), .gold_hi = PIX15(31, 30, 16), .gold_dim = PIX15(18, 12, 3),
    .trev_hi = PIX15(31, 29, 18), .trev_body = PIX15(31, 22, 5),
    .trev_lo = PIX15(23, 15, 3), .trev_line = PIX15(12, 8, 2),
    .trev_gloss = PIX15(31, 31, 28),
    .phone_hi = PIX15(31, 28, 12), .phone_body = PIX15(18, 11, 2),
    .phone_line = PIX15(8, 4, 1),
    .eye = PIX15(10, 6, 2), .blush = PIX15(31, 14, 16),
    .mouth = PIX15(12, 7, 2), .tongue = PIX15(31, 16, 18),
    .meter_off = PIX15(16, 11, 4), .coral = PIX15(31, 10, 8)
};

static const TopPal *top_pal(const Game *g)
{
    return g->turbo ? &TOP_GOLD : &TOP_MINT;
}

typedef struct {
    uint16_t bg, topbar, line, line_hi;
    uint16_t accent, accent_hi, accent_dim, accent_dark;
    uint16_t text, dim, dark, white;
    uint16_t cell_off, cell_border, cell_beat;
    uint16_t btn, btn_border, btn_hi;
    uint16_t play_btn, play_border, stop_btn, stop_border;
    uint16_t save_btn, save_border, load_btn, load_border, clear_btn, clear_border;
    uint16_t wave_btn, wave_border, note_btn, note_border;
    uint16_t gold, gold_hi, gold_dim;
} BotPal;

static const BotPal BOT_MINT = {
    .bg = PIX15(3, 4, 9), .topbar = PIX15(4, 6, 11),
    .line = PIX15(6, 10, 16), .line_hi = PIX15(10, 16, 24),
    .accent = PIX15(7, 27, 23), .accent_hi = PIX15(19, 31, 29),
    .accent_dim = PIX15(3, 15, 13), .accent_dark = PIX15(2, 8, 7),
    .text = PIX15(31, 31, 31), .dim = PIX15(16, 21, 29), .dark = PIX15(1, 2, 5),
    .white = PIX15(31, 31, 31),
    .cell_off = PIX15(5, 7, 13), .cell_border = PIX15(11, 16, 25), .cell_beat = PIX15(6, 9, 17),
    .btn = PIX15(8, 11, 19), .btn_border = PIX15(22, 30, 44), .btn_hi = PIX15(17, 23, 34),
    .play_btn = PIX15(5, 22, 17), .play_border = PIX15(14, 31, 26),
    .stop_btn = PIX15(27, 7, 9), .stop_border = PIX15(31, 16, 16),
    .save_btn = PIX15(5, 20, 15), .save_border = PIX15(12, 30, 24),
    .load_btn = PIX15(7, 13, 27), .load_border = PIX15(14, 25, 42),
    .clear_btn = PIX15(25, 8, 10), .clear_border = PIX15(31, 16, 16),
    .wave_btn = PIX15(13, 9, 24), .wave_border = PIX15(24, 17, 40),
    .note_btn = PIX15(7, 19, 21), .note_border = PIX15(14, 30, 32),
    .gold = PIX15(31, 25, 6), .gold_hi = PIX15(31, 30, 16), .gold_dim = PIX15(18, 12, 3)
};

static const BotPal BOT_GOLD = {
    .bg = PIX15(8, 6, 3), .topbar = PIX15(16, 11, 4),
    .line = PIX15(22, 15, 5), .line_hi = PIX15(30, 21, 7),
    .accent = PIX15(31, 25, 6), .accent_hi = PIX15(31, 30, 16),
    .accent_dim = PIX15(18, 12, 3), .accent_dark = PIX15(8, 5, 2),
    .text = PIX15(31, 30, 25), .dim = PIX15(21, 17, 9), .dark = PIX15(5, 3, 1),
    .white = PIX15(31, 31, 26),
    .cell_off = PIX15(11, 8, 4), .cell_border = PIX15(22, 16, 6), .cell_beat = PIX15(14, 10, 5),
    .btn = PIX15(18, 13, 5), .btn_border = PIX15(30, 22, 8), .btn_hi = PIX15(28, 20, 7),
    .play_btn = PIX15(5, 22, 17), .play_border = PIX15(14, 31, 26),
    .stop_btn = PIX15(27, 7, 9), .stop_border = PIX15(31, 16, 16),
    .save_btn = PIX15(5, 20, 15), .save_border = PIX15(12, 30, 24),
    .load_btn = PIX15(7, 13, 27), .load_border = PIX15(14, 25, 42),
    .clear_btn = PIX15(25, 8, 10), .clear_border = PIX15(31, 16, 16),
    .wave_btn = PIX15(13, 9, 24), .wave_border = PIX15(24, 17, 40),
    .note_btn = PIX15(7, 19, 21), .note_border = PIX15(14, 30, 32),
    .gold = PIX15(31, 25, 6), .gold_hi = PIX15(31, 30, 16), .gold_dim = PIX15(18, 12, 3)
};

static const BotPal *bot_pal(const Game *g)
{
    return g->turbo ? &BOT_GOLD : &BOT_MINT;
}

/* ============================================================ top screen */

#define HERO_MW 104
#define HERO_MH 96
#define HERO_BX 18
#define HERO_BY 14
#define HERO_W  68
#define HERO_H  64

static uint8_t hero_mask[HERO_MW * HERO_MH];

static void m_clear(uint8_t *m, int mw, int mh)
{
    int i;
    for (i = 0; i < mw * mh; i++) m[i] = 0;
}

static void m_rrect(uint8_t *m, int mw, int mh, int x, int y, int w, int h, int r, int v)
{
    int row;
    if (w <= 0 || h <= 0) return;
    if (r > w / 2) r = w / 2;
    if (r > h / 2) r = h / 2;
    for (row = 0; row < h; row++) {
        int in = rrect_inset(row, h, r);
        int xl = x + in, xr = x + w - 1 - in;
        int yy = y + row, px;
        if (yy < 0 || yy >= mh) continue;
        if (xl < 0) xl = 0;
        if (xr >= mw) xr = mw - 1;
        for (px = xl; px <= xr; px++) m[yy * mw + px] = (uint8_t)v;
    }
}

static void m_ellipse(uint8_t *m, int mw, int mh, int cx, int cy, int rx, int ry, int v)
{
    int dy;
    if (rx <= 0 || ry <= 0) return;
    for (dy = -ry; dy <= ry; dy++) {
        int yy = cy + dy;
        int hw, xl, xr, px;
        if (yy < 0 || yy >= mh) continue;
        hw = isqrt_i(rx * rx * (ry * ry - dy * dy)) / ry;
        xl = cx - hw;
        xr = cx + hw;
        if (xl < 0) xl = 0;
        if (xr >= mw) xr = mw - 1;
        for (px = xl; px <= xr; px++) m[yy * mw + px] = (uint8_t)v;
    }
}

/* 2px top bevel highlight, bottom bevel shade and 1px outline around mask */
static void m_blit(uint16_t *fb, const uint8_t *m, int mw, int mh, int ox, int oy,
                   uint16_t col_hi, uint16_t col_body, uint16_t col_lo, uint16_t col_line)
{
    int x, y;
    for (y = 0; y < mh; y++) {
        for (x = 0; x < mw; x++) {
            int sx = ox + x, sy = oy + y;
            int v = m[y * mw + x];
            if ((unsigned)sx >= (unsigned)SCREEN_W || (unsigned)sy >= (unsigned)SCREEN_H) continue;
            if (v) {
                int up1 = (y > 0) ? m[(y - 1) * mw + x] : 0;
                int up2 = (y > 1) ? m[(y - 2) * mw + x] : 0;
                int dn1 = (y < mh - 1) ? m[(y + 1) * mw + x] : 0;
                int dn2 = (y < mh - 2) ? m[(y + 2) * mw + x] : 0;
                uint16_t c;
                if (!up1 || !up2) c = col_hi;
                else if (!dn1 || !dn2) c = col_lo;
                else c = col_body;
                fb[sy * SCREEN_W + sx] = c;
            } else {
                int n = 0;
                if (x > 0 && m[y * mw + x - 1]) n = 1;
                else if (x < mw - 1 && m[y * mw + x + 1]) n = 1;
                else if (y > 0 && m[(y - 1) * mw + x]) n = 1;
                else if (y < mh - 1 && m[(y + 1) * mw + x]) n = 1;
                else if (x > 0 && y > 0 && m[(y - 1) * mw + x - 1]) n = 1;
                else if (x < mw - 1 && y > 0 && m[(y - 1) * mw + x + 1]) n = 1;
                else if (x > 0 && y < mh - 1 && m[(y + 1) * mw + x - 1]) n = 1;
                else if (x < mw - 1 && y < mh - 1 && m[(y + 1) * mw + x + 1]) n = 1;
                if (n) fb[sy * SCREEN_W + sx] = col_line;
            }
        }
    }
}

static void mask_ellipse_paint(uint16_t *fb, int ox, int oy, int mcx, int mcy, int rx, int ry, uint16_t col)
{
    int dy, dx;
    if (rx <= 0 || ry <= 0) return;
    for (dy = -ry; dy <= ry; dy++) {
        for (dx = -rx; dx <= rx; dx++) {
            int mx2 = mcx + dx, my2 = mcy + dy;
            if (mx2 < 0 || mx2 >= HERO_MW || my2 < 0 || my2 >= HERO_MH) continue;
            if (dx * dx * rx * rx + dy * dy * ry * ry > rx * rx * ry * ry) continue;
            if (!hero_mask[my2 * HERO_MW + mx2]) continue;
            gfx_pixel(fb, ox + mx2, oy + my2, col);
        }
    }
}

static void hero_eye(uint16_t *fb, int ex, int ey, int rx, int ry, int blink, int happy,
                     uint16_t col_eye, uint16_t col_white)
{
    if (happy) {
        int i;
        for (i = -rx; i <= rx; i++) {
            int yy = ey - 1 + (i * i * 3) / (rx * rx + 1);
            gfx_vline(fb, ex + i, yy, yy + 1, col_eye);
        }
        return;
    }
    if (blink) {
        gfx_fill_rect(fb, ex - rx, ey, rx * 2 + 1, 2, col_eye);
        return;
    }
    gfx_fill_ellipse(fb, ex, ey, rx, ry, col_eye);
    gfx_fill_circle(fb, ex - rx / 2, ey - ry / 2, 2, col_white);
    gfx_fill_circle(fb, ex + 1, ey + ry / 2, 1, col_white);
}

static void hero_headphones(uint16_t *fb, const TopPal *p, int cx, int top_y, int w)
{
    int R = w / 2 + 2;
    int cy = top_y + R;
    int x, i;
    int cupw = imax(8, w / 6);
    int cuph = imax(14, w / 3);
    int cupy = top_y + (w * 9) / 20;
    int lx, rx2;
    for (x = -R; x <= R; x++) {
        int yy = isqrt_i(R * R - x * x);
        int sx = cx + x, sy = cy - yy;
        gfx_fill_rect(fb, sx, sy - 1, 1, 4, p->phone_line);
        gfx_fill_rect(fb, sx, sy, 1, 2, p->phone_body);
        if ((x & 3) == 0) gfx_pixel(fb, sx, sy, p->phone_hi);
    }
    lx = cx - R - cupw / 2 + 3;
    rx2 = cx + R - cupw / 2 - 2;
    for (i = 0; i < 2; i++) {
        int x0 = i == 0 ? lx : rx2;
        gfx_fill_round_rect(fb, x0, cupy, cupw, cuph, 4, p->phone_line);
        gfx_fill_round_rect(fb, x0 + 1, cupy + 1, cupw - 2, cuph - 2, 3, p->phone_body);
        gfx_fill_round_rect(fb, x0 + 2, cupy + 2, cupw - 4, 3, 1, p->phone_hi);
        gfx_fill_circle(fb, x0 + cupw / 2, cupy + cuph / 2, 2, p->accent);
        gfx_pixel(fb, x0 + cupw / 2 - 1, cupy + cuph / 2 - 1, p->white);
    }
}

static void draw_stick(uint16_t *fb, int x0, int y0, int x1, int y1, uint16_t col, uint16_t tip)
{
    int w = iabs(x1 - x0) > 14 ? 2 : 1;
    if (w == 2) gfx_line(fb, x0 + 1, y0, x1 + 1, y1, col);
    gfx_line(fb, x0, y0, x1, y1, col);
    gfx_fill_circle(fb, x1, y1, 2, tip);
}

/* true while any transport (sequencer or SONG page) is running */
static int hero_playing(const Game *g)
{
    return g->song_mode ? g->song_playing : g->playing;
}

static int hero_bob(const Game *g)
{
    int total, phase, tri;
    if (!hero_playing(g)) return (g->frame / 24) & 1;
    if (g->song_mode) {
        /* 120 BPM = one beat every 30 frames; the bob height follows the live
         * voice energy so Trevor bops harder when the voices are busy */
        int amp = 2 + (g->song_eq[0] + g->song_eq[1] + g->song_eq[2]) / 10;
        int pos = g->song_pos % 30;
        if (amp > 6) amp = 6;
        tri = (pos < 15) ? (pos * 128) / 15 : ((30 - pos) * 128) / 15;
        return (tri * amp) / 128;
    }
    total = g->step_pos * STEP_UNITS + g->step_acc;
    phase = total % (STEP_UNITS * 4);
    tri = (phase * 256) / (STEP_UNITS * 4);
    if (tri > 128) tri = 256 - tri;
    return (tri * 6) / 128;
}

static void draw_music_note(uint16_t *fb, int x, int y, uint16_t col)
{
    gfx_fill_ellipse(fb, x + 3, y + 8, 3, 2, col);
    gfx_vline(fb, x + 5, y, y + 8, col);
    gfx_vline(fb, x + 6, y, y + 6, col);
    gfx_pixel(fb, x + 7, y + 1, col);
    gfx_pixel(fb, x + 7, y + 2, col);
    gfx_pixel(fb, x + 8, y + 2, col);
}

static void draw_sparkle(uint16_t *fb, int cx, int cy, int r, uint16_t col)
{
    int i;
    for (i = 1; i <= r; i++) {
        gfx_pixel(fb, cx + i, cy, col);
        gfx_pixel(fb, cx - i, cy, col);
        gfx_pixel(fb, cx, cy + i, col);
        gfx_pixel(fb, cx, cy - i, col);
    }
    gfx_pixel(fb, cx, cy, col);
    if (r >= 2) {
        gfx_pixel(fb, cx + 1, cy + 1, col);
        gfx_pixel(fb, cx - 1, cy + 1, col);
        gfx_pixel(fb, cx + 1, cy - 1, col);
        gfx_pixel(fb, cx - 1, cy - 1, col);
    }
}

static void draw_hero(uint16_t *fb, const Game *g, const TopPal *p)
{
    int bob = hero_bob(g);
    int ox = 6;
    int oy = 46 + bob;
    int rad, gap, t, sr, stem, mid_end, y1, y2;
    int blink, happy, open;
    int gx, gy, grx, gry, dx, dy;

    m_clear(hero_mask, HERO_MW, HERO_MH);

    rad = (HERO_H * 34) / 100;
    gap = HERO_H / 8;
    t = (HERO_H - 2 * gap) / 3;
    gap = (HERO_H - 3 * t) / 2;
    y1 = t;
    y2 = 2 * t + gap;
    sr = gap / 2;
    stem = (HERO_W * 27) / 100;
    mid_end = (HERO_W * 68) / 100;

    m_rrect(hero_mask, HERO_MW, HERO_MH, HERO_BX, HERO_BY, HERO_W, HERO_H, rad, 1);
    m_rrect(hero_mask, HERO_MW, HERO_MH, HERO_BX + stem - sr, HERO_BY + y1,
            HERO_W - stem + sr + 6, gap, sr, 0);
    m_rrect(hero_mask, HERO_MW, HERO_MH, HERO_BX + mid_end - sr, HERO_BY + y2,
            HERO_W - mid_end + sr + 6, gap, sr, 0);

    /* feet */
    m_ellipse(hero_mask, HERO_MW, HERO_MH, HERO_BX + (HERO_W * 28) / 100, HERO_BY + HERO_H + 2, 7, 5, 1);
    m_ellipse(hero_mask, HERO_MW, HERO_MH, HERO_BX + (HERO_W * 72) / 100, HERO_BY + HERO_H + 2, 7, 5, 1);
    /* arms */
    m_ellipse(hero_mask, HERO_MW, HERO_MH, HERO_BX - 1, HERO_BY + (HERO_H * 62) / 100, 6, 7, 1);
    m_ellipse(hero_mask, HERO_MW, HERO_MH, HERO_BX + HERO_W - 1, HERO_BY + (HERO_H * 62) / 100, 6, 7, 1);

    m_blit(fb, hero_mask, HERO_MW, HERO_MH, ox, oy,
           p->trev_hi, p->trev_body, p->trev_lo, p->trev_line);

    /* glossy shine top-left */
    gx = HERO_BX + (HERO_W * 24) / 100;
    gy = HERO_BY + (HERO_H * 10) / 100;
    grx = 6;
    gry = 3;
    for (dy = -gry; dy <= gry; dy++) {
        for (dx = -grx; dx <= grx; dx++) {
            int vx = gy + dy, vy = gx + dx;
            if (vx < 0 || vx >= HERO_MH || vy < 0 || vy >= HERO_MW) continue;
            if (dx * dx * grx * grx + dy * dy * gry * gry > grx * grx * gry * gry) continue;
            if (hero_mask[vx * HERO_MW + vy]) gfx_pixel(fb, ox + vy, oy + vx, p->trev_gloss);
        }
    }

    /* blush + face */
    mask_ellipse_paint(fb, ox, oy, 30, 51, 4, 2, p->blush);
    mask_ellipse_paint(fb, ox, oy, 66, 51, 4, 2, p->blush);

    blink = ((g->frame + 23) % 151) < 5;
    happy = (g->unlock_flash > 0) || (g->turbo && hero_playing(g) && (g->frame % 40) < 6);
    if (g->song_mode && g->song_playing &&
        (g->song_eq[0] + g->song_eq[1] + g->song_eq[2]) >= 30 && (g->frame % 44) < 9)
        happy = 1;
    if (g->turbo && !hero_playing(g)) happy = 1;
    hero_eye(fb, ox + 38, oy + 43, 5, 9, blink, happy, p->eye, p->white);
    hero_eye(fb, ox + 58, oy + 43, 5, 9, blink, happy, p->eye, p->white);

    open = hero_playing(g);
    if (open) {
        gfx_fill_ellipse(fb, ox + 48, oy + 55, 4, 3, p->eye);
        gfx_fill_ellipse(fb, ox + 48, oy + 56, 2, 1, p->tongue);
    } else {
        gfx_pixel(fb, ox + 45, oy + 54, p->eye);
        gfx_pixel(fb, ox + 46, oy + 55, p->eye);
        gfx_pixel(fb, ox + 47, oy + 55, p->eye);
        gfx_pixel(fb, ox + 48, oy + 55, p->eye);
        gfx_pixel(fb, ox + 49, oy + 55, p->eye);
        gfx_pixel(fb, ox + 50, oy + 55, p->eye);
        gfx_pixel(fb, ox + 51, oy + 54, p->eye);
    }

    /* headphones + drumsticks */
    hero_headphones(fb, p, 58, oy + HERO_BY, HERO_W);
    draw_stick(fb, ox + 18, oy + 50, ox + 5, oy + 33, PIX15(30, 28, 20), p->accent_hi);
    draw_stick(fb, ox + 88, oy + 50, ox + 101, oy + 33, PIX15(30, 28, 20), p->accent_hi);

    /* floating music notes while playing */
    if (hero_playing(g)) {
        int i;
        int speed = (g->song_mode && g->song_voices >= 4) ? 3 : 2;
        for (i = 0; i < 3; i++) {
            int period = 52 + i * 9;
            int tt = (g->frame * speed + i * 19) % period;
            int ny = 66 - tt;
            int nx = (i == 0) ? 5 : (i == 1 ? 97 : 106);
            if (ny >= 18 && ny <= 62)
                draw_music_note(fb, nx, ny, (i == 1) ? TRACK_HI[3] : p->accent_hi);
        }
    }

    /* gold sparkles around the stage in 420 TURBO */
    if (g->turbo) {
        static const int8_t sp[5][2] = { { 12, 26 }, { 104, 22 }, { 15, 100 }, { 108, 98 }, { 103, 60 } };
        int k;
        for (k = 0; k < 5; k++) {
            int tw = ((g->frame / 6) + k * 2) % 4;
            int r = (tw == 0) ? 3 : (tw == 1 ? 2 : (tw == 2 ? 1 : 0));
            if (r > 0) draw_sparkle(fb, sp[k][0], sp[k][1], r, (k & 1) ? p->gold_hi : p->white);
        }
    }
}

static int step_has_any(const Game *g, int step)
{
    int t;
    for (t = 0; t < NUM_TRACKS; t++)
        if (CELL_ON(g->cells[g->cur_pattern][t][step])) return 1;
    return 0;
}

static void draw_toast(uint16_t *fb, const Game *g, const TopPal *p)
{
    int w, x, y = 106;
    if (g->toast_t <= 0 || g->toast[0] == 0) return;
    w = gfx_text_width(g->toast, 1) + 20;
    if (w > 248) w = 248;
    x = (SCREEN_W - w) / 2;
    gfx_fill_round_rect(fb, x + 1, y + 2, w, 20, 7, PIX15(1, 2, 4));
    gfx_fill_round_rect(fb, x, y, w, 20, 7, p->accent_hi);
    gfx_round_rect_line(fb, x, y, w, 20, 7, p->accent);
    gfx_text_center(fb, 128, y + 7, g->toast, PIX15(2, 4, 7), 1);
}

/* SONG page right-hand panels: big MM:SS clock, live voice count, title,
 * BASS/MID/LEAD energy EQ and the full-width song progress bar */
static void draw_song_top_panels(const Game *g, uint16_t *fb, const TopPal *p)
{
    char buf[SBUF_CAP];
    int i, k, t;

    /* time + live voice count box */
    gfx_round_rect(fb, 118, 22, 132, 48, 8, p->panel, p->accent_dim);
    gfx_hline(fb, 124, 243, 24, p->line_hi);
    gfx_text(fb, 124, 28, "TIME", p->accent, 1);
    {
        char tb[12];
        format_mmss(tb, SONG_TOTAL_FRAMES);
        str_copy(buf, "TOTAL ");
        str_cat(buf, tb);
        gfx_text_right(fb, 244, 28, buf, p->dim, 1);
    }
    format_mmss(buf, g->song_pos);
    gfx_text_shadow(fb, 120, 38, buf, g->turbo ? p->gold_hi : p->text,
                    g->turbo ? p->accent_dim : p->accent_dark, 3);
    gfx_text_right(fb, 244, 41, "VOICE", p->dim, 1);
    str_copy(buf, "");
    str_cat_int(buf, g->song_voices);
    str_cat(buf, "/6");
    gfx_text_right(fb, 244, 50, buf, g->song_playing ? p->accent_hi : p->dim, 2);

    /* song title box */
    gfx_round_rect(fb, 118, 72, 132, 24, 6, p->panel, p->line_hi);
    gfx_fill_rect(fb, 122, 78, 2, 12, p->accent);
    gfx_text(fb, 126, 80, game_song_title(), p->text, 1);

    /* BASS / MID / LEAD voice EQ box */
    gfx_round_rect(fb, 118, 98, 132, 48, 6, p->panel, p->line_hi);
    for (i = 0; i < 3; i++) {
        int colx = 121 + i * 43;
        int segs = (g->song_eq[i] * 7 + 8) / 16;
        if (segs > 7) segs = 7;
        gfx_round_rect(fb, colx + 4, 102, 35, 29, 3, PIX15(1, 2, 5), p->line);
        for (k = 0; k < 7; k++) {
            int sx = colx + 10;
            int sy = 126 - k * 4;
            uint16_t c;
            if (k < segs) c = (k == segs - 1) ? SONG_REG_HI[i] : SONG_REG_BODY[i];
            else c = p->meter_off;
            gfx_fill_rect(fb, sx, sy, 22, 3, c);
        }
        gfx_text_center(fb, colx + 21, 134, SONG_GROUP_NAMES[i], SONG_REG_HI[i], 1);
    }

    /* full-width live song progress bar (30 s tick marks + playhead) */
    gfx_round_rect(fb, 4, 147, 248, 21, 6, p->panel, p->line_hi);
    {
        int bx = 10, bw = 236, by = 152, bh = 11;
        int fill = (g->song_pos * bw) / SONG_TOTAL_FRAMES;
        int hx;
        gfx_fill_round_rect(fb, bx, by, bw, bh, 4, PIX15(1, 2, 5));
        if (fill > 0) {
            int fw = fill < 9 ? 9 : fill;
            gfx_fill_round_rect(fb, bx, by, fw, bh, 4, p->accent);
            gfx_hline(fb, bx + 3, bx + fw - 4, by + 1, p->accent_hi);
        }
        for (t = 1800; t < SONG_TOTAL_FRAMES; t += 1800) {
            int mx = bx + (t * bw) / SONG_TOTAL_FRAMES;
            gfx_vline(fb, mx, by + 2, by + bh - 3, p->accent_dim);
        }
        hx = bx + fill;
        if (hx > bx + bw - 4) hx = bx + bw - 4;
        gfx_fill_round_rect(fb, hx - 2, by - 3, 6, bh + 6, 2, g->song_playing ? p->white : p->dim);
        gfx_fill_round_rect(fb, hx - 1, by - 2, 4, bh + 4, 1, g->song_playing ? p->accent_hi : p->white);
    }

    /* key hints (count comes from the generated clean table) */
    str_copy(buf, "CLEAN MELODY - ");
    str_cat_int(buf, SONG_EVENT_COUNT);
    str_cat(buf, " NOTES, 3 VOICES");
    gfx_text_center(fb, 128, 172, buf, p->dim, 1);
    gfx_text_center(fb, 128, 181, "START: PLAY/STOP  L+R: EXIT  TAP SEEK", p->dim, 1);
}

void game_render_top(const Game *g, uint16_t *fb)
{
    const TopPal *p = top_pal(g);
    int i, t;
    int playing_any = hero_playing(g);

    gfx_clear(fb, p->bg0);
    gfx_gradient_rect(fb, 0, 0, SCREEN_W, SCREEN_H, p->bg0, p->bg1);

    /* subtle studio dot grid */
    {
        int gx, gy;
        for (gy = 20; gy < 146; gy += 12)
            for (gx = 4 + ((gy / 12) & 1) * 6; gx < SCREEN_W; gx += 12)
                gfx_pixel(fb, gx, gy, p->line);
    }

    /* header bar */
    gfx_fill_rect(fb, 0, 0, SCREEN_W, 15, p->panel2);
    gfx_hline(fb, 0, SCREEN_W - 1, 15, p->line_hi);
    /* tiny ㅌ logo */
    gfx_fill_rect(fb, 5, 3, 9, 3, p->accent);
    gfx_fill_rect(fb, 5, 7, 9, 3, p->accent);
    gfx_fill_rect(fb, 5, 11, 9, 2, p->accent);
    gfx_fill_rect(fb, 5, 3, 3, 10, p->accent);
    gfx_text(fb, 19, 4, "TREVOR BEAT DS", p->accent_hi, 1);
    gfx_text(fb, 106, 4, "v1.1.2", p->dim, 1);
    if (g->song_mode) gfx_text(fb, 146, 4, "FULL SONG", p->accent_hi, 1);

    /* PLAY / STOP status pill */
    gfx_round_rect(fb, 203, 1, 48, 13, 6, p->accent_dark, p->accent_dim);
    gfx_fill_circle(fb, 211, 7, 3, playing_any ? p->accent_hi : p->coral);
    gfx_text(fb, 217, 4, playing_any ? "PLAY" : "STOP", playing_any ? p->accent_hi : p->text, 1);

    /* dance pad glow + shadow under Trevor */
    gfx_fill_ellipse(fb, 58, 141, 38, 6, p->accent_dark);
    gfx_fill_ellipse(fb, 58, 140, 30, 4, gfx_mix(p->bg1, p->accent, 5));
    gfx_hline(fb, 12, 110, 146, p->line_hi);

    draw_hero(fb, g, p);

    if (g->song_mode) {
        draw_song_top_panels(g, fb, p);
        draw_toast(fb, g, p);
        return;
    }

    /* BPM / pattern box */
    gfx_round_rect(fb, 118, 22, 132, 48, 8, p->panel, p->accent_dim);
    gfx_hline(fb, 124, 243, 24, p->line_hi);
    gfx_text(fb, 124, 28, g->turbo ? "TURBO BPM" : "BPM", g->turbo ? p->gold_hi : p->accent, 1);
    if (g->turbo) {
        /* big 420 digits below already show the tempo */
    } else if (g->bpm == 42) {
        gfx_text(fb, 150, 28, "TAP ME!", p->gold_hi, 1);
    }
    {
        char buf[SBUF_CAP];
        str_copy(buf, "");
        str_cat_int(buf, game_effective_bpm(g));
        gfx_text_shadow(fb, 124, 37, buf, g->turbo ? p->gold_hi : p->text,
                        g->turbo ? p->accent_dim : p->accent_dark, 4);
    }
    {
        char buf[4];
        buf[0] = (char)('A' + g->cur_pattern);
        buf[1] = 0;
        gfx_text_center(fb, 221, 28, "PAT", p->dim, 1);
        gfx_text_center_shadow(fb, 221, 37, buf, p->accent_hi, p->accent_dark, 4);
    }

    /* preset box */
    gfx_round_rect(fb, 118, 72, 132, 24, 6, p->panel, p->line_hi);
    gfx_fill_rect(fb, 122, 78, 2, 12, p->accent);
    gfx_text(fb, 128, 80, "PRESET", p->dim, 1);
    gfx_text(fb, 170, 80, game_preset_name(g->preset), p->text, 1);

    /* EQ meter box */
    gfx_round_rect(fb, 118, 98, 132, 48, 6, p->panel, p->line_hi);
    for (t = 0; t < NUM_TRACKS; t++) {
        int colx = 121 + t * 32;
        int segs = (g->track_env[t] * 7) / 16;
        int k;
        if (segs > 7) segs = 7;
        gfx_round_rect(fb, colx + 4, 102, 22, 29, 3, PIX15(1, 2, 5), p->line);
        for (k = 0; k < 7; k++) {
            int sx = colx + 8;
            int sy = 126 - k * 4;
            uint16_t c;
            if (k < segs) c = (k == segs - 1) ? TRACK_HI[t] : TRACK_BODY[t];
            else c = p->meter_off;
            gfx_fill_rect(fb, sx, sy, 14, 3, c);
        }
        gfx_text_center(fb, colx + 15, 134, game_track_name(t), TRACK_HI[t], 1);
    }

    /* 16-step playhead LED bar */
    gfx_round_rect(fb, 4, 147, 248, 21, 6, p->panel, p->line_hi);
    for (i = 0; i < NUM_STEPS; i++) {
        int x = 9 + i * 15, y = 152, w = 13, h = 11;
        int cur = g->playing && i == g->step_pos;
        int act = step_has_any(g, i);
        if (cur) {
            gfx_fill_round_rect(fb, x - 2, y - 2, w + 4, h + 4, 5, p->accent_dim);
            gfx_fill_round_rect(fb, x, y, w, h, 3, g->turbo ? p->gold_hi : p->accent_hi);
            gfx_hline(fb, x + 3, x + w - 4, y + 2, p->white);
        } else if (act) {
            gfx_round_rect(fb, x, y, w, h, 3, p->accent_dim, p->accent);
            gfx_hline(fb, x + 3, x + w - 4, y + 2, p->accent);
        } else {
            gfx_round_rect(fb, x, y, w, h, 3, p->panel2, p->line_hi);
        }
        if ((i % 4) == 0) gfx_fill_rect(fb, x + 5, 165, 3, 1, p->line_hi);
    }

    /* key hints */
    gfx_text_center(fb, 128, 172, "D-PAD+A EDIT  B NOTE/ACC  START PLAY", p->dim, 1);
    gfx_text_center(fb, 128, 181, "L/R PATTERN  X/Y BPM  SELECT PRESET", p->dim, 1);

    /* status toast on top of everything */
    draw_toast(fb, g, p);
}

/* ============================================================ bottom screen */

static void draw_key(uint16_t *fb, int x, int y, int w, int h, uint16_t fill, uint16_t border, uint16_t hi)
{
    gfx_fill_round_rect(fb, x, y + 1, w, h, 5, gfx_shade(fill, 35, 100));
    gfx_fill_round_rect(fb, x, y, w, h - 1, 5, fill);
    gfx_round_rect_line(fb, x, y, w, h - 1, 5, border);
    gfx_hline(fb, x + 4, x + w - 5, y + 2, hi);
}

static void label2(uint16_t *fb, int x, int y, const char *label, const char *value,
                   uint16_t c_label, uint16_t c_value)
{
    gfx_text(fb, x, y + 3, label, c_label, 1);
    gfx_text(fb, x, y + 11, value, c_value, 1);
}

/* SONG page (v1.1): top toolbar + big MM:SS + 64-bin timeline seek + 6 voice strips */
static void render_bottom_song(const Game *g, uint16_t *fb, const BotPal *p)
{
    char buf[SBUF_CAP];
    int i, k;

    gfx_clear(fb, p->bg);

    /* top toolbar */
    gfx_fill_rect(fb, 0, 0, SCREEN_W, 23, p->topbar);
    gfx_hline(fb, 0, SCREEN_W - 1, 23, p->line_hi);

    /* PLAY / STOP */
    if (g->song_playing) {
        draw_key(fb, BTN_PLAY_X, BTN_PLAY_Y, BTN_PLAY_W, BTN_PLAY_H,
                 p->stop_btn, p->stop_border, PIX15(31, 22, 22));
        gfx_text_center(fb, BTN_PLAY_X + BTN_PLAY_W / 2, BTN_PLAY_Y + 7, "STOP", p->text, 1);
    } else {
        draw_key(fb, BTN_PLAY_X, BTN_PLAY_Y, BTN_PLAY_W, BTN_PLAY_H,
                 p->play_btn, p->play_border, p->accent_hi);
        gfx_text_center(fb, BTN_PLAY_X + BTN_PLAY_W / 2, BTN_PLAY_Y + 7, "PLAY", p->text, 1);
    }

    /* RESTART */
    draw_key(fb, SG_RESTART_X, SG_TOP_Y, SG_RESTART_W, SG_TOP_H, p->wave_btn, p->wave_border, PIX15(26, 20, 44));
    gfx_text_center(fb, SG_RESTART_X + SG_RESTART_W / 2, SG_TOP_Y + 7, "RESTART", p->text, 1);

    /* LOOP */
    if (g->song_loop) {
        draw_key(fb, SG_LOOP_X, SG_TOP_Y, SG_LOOP_W, SG_TOP_H, p->accent, p->accent_hi, p->accent_hi);
        gfx_text_center(fb, SG_LOOP_X + SG_LOOP_W / 2, SG_TOP_Y + 7, "LOOP ON", p->dark, 1);
    } else {
        draw_key(fb, SG_LOOP_X, SG_TOP_Y, SG_LOOP_W, SG_TOP_H, p->btn, p->btn_border, p->btn_hi);
        gfx_text_center(fb, SG_LOOP_X + SG_LOOP_W / 2, SG_TOP_Y + 7, "LOOP OFF", p->text, 1);
    }

    /* SOUND */
    draw_key(fb, SG_SOUND_X, SG_TOP_Y, SG_SOUND_W, SG_TOP_H, p->btn, p->btn_border, p->btn_hi);
    gfx_text_center(fb, SG_SOUND_X + SG_SOUND_W / 2, SG_TOP_Y + 2, "SOUND", p->dim, 1);
    gfx_text_center(fb, SG_SOUND_X + SG_SOUND_W / 2, SG_TOP_Y + 10, g->sound_on ? "ON" : "OFF",
                    g->sound_on ? p->accent_hi : PIX15(31, 10, 10), 1);

    /* EXIT back to the sequencer (patterns untouched) */
    draw_key(fb, SG_EXIT_X, SG_TOP_Y, SG_EXIT_W, SG_TOP_H, p->stop_btn, p->stop_border, PIX15(31, 22, 22));
    gfx_text_center(fb, SG_EXIT_X + SG_EXIT_W / 2, SG_TOP_Y + 7, "EXIT", p->text, 1);

    /* now playing panel: big MM:SS / total / percent */
    gfx_round_rect(fb, 4, 26, 248, 38, 6, p->dark, p->line_hi);
    gfx_text(fb, 10, 30, "NOW PLAYING", p->dim, 1);
    str_copy(buf, "");
    str_cat_int(buf, SONG_EVENT_COUNT);
    str_cat(buf, " NOTES");
    gfx_text_right(fb, 246, 30, buf, p->dim, 1);
    format_mmss(buf, g->song_pos);
    gfx_text_shadow(fb, 10, 39, buf, g->turbo ? p->gold_hi : p->text,
                    g->turbo ? p->accent_dim : p->accent_dark, 3);
    {
        char tb[12];
        format_mmss(tb, SONG_TOTAL_FRAMES);
        str_copy(buf, "/ ");
        str_cat(buf, tb);
        gfx_text(fb, 104, 46, buf, p->dim, 2);
    }
    {
        char pb[8];
        int pct = (g->song_pos * 100) / SONG_TOTAL_FRAMES;
        str_copy(pb, "");
        str_cat_int(pb, pct);
        str_cat(pb, "%");
        gfx_text_right(fb, 246, 46, pb, p->accent_hi, 2);
    }

    /* timeline overview: 64 energy bins, played part lit, tap to seek */
    gfx_round_rect(fb, 4, 67, 248, 33, 5, p->dark, p->line_hi);
    {
        int bx = SG_BAR_X, by = SG_BAR_Y, bw = SG_BAR_W, bh = SG_BAR_H;
        int base = by + bh;
        int cx = bx + (g->song_pos * bw) / SONG_TOTAL_FRAMES;
        gfx_hline(fb, bx, bx + bw - 1, base, p->line_hi);
        for (i = 0; i < SONG_ENERGY_BINS; i++) {
            int xa = bx + (i * bw) / SONG_ENERGY_BINS;
            int xb = bx + ((i + 1) * bw) / SONG_ENERGY_BINS;
            int w = xb - xa - 1;
            int h = 1 + (song_jump_dash_energy[i] * (bh - 2)) / 15;
            int mid;
            uint16_t c;
            if (w < 1) w = 1;
            mid = xa + w / 2;
            if (mid <= cx) c = (cx - mid <= 8) ? p->white : p->accent;
            else if (mid - cx <= 8) c = p->accent_dim;
            else c = p->line_hi;
            gfx_fill_rect(fb, xa, base - h, w, h, c);
        }
        gfx_vline(fb, cx, by, base, g->song_playing ? p->white : p->dim);
        gfx_fill_rect(fb, cx - 1, by - 1, 3, 3, g->song_playing ? p->white : p->dim);
    }

    /* 6 live voice strips: note name, velocity and a draining 7-segment bar */
    for (i = 0; i < SONG_VOICES; i++) {
        int sx = SG_VOICE_X0 + i * SG_VOICE_STRIDE;
        int sy = SG_VOICE_Y;
        const SongVoice *v = &g->song_v[i];
        int grp = game_song_group(v->midi);
        int segs = game_song_voice_segs(g, i);
        uint16_t body = SONG_REG_BODY[grp];
        uint16_t hi = SONG_REG_HI[grp];
        uint16_t fill, border;

        if (v->active) {
            fill = gfx_mix(p->bg, body, 4);
            border = (g->song_voice_env[i] > 9) ? p->white : hi;
        } else {
            fill = p->cell_off;
            border = p->cell_border;
            body = p->cell_off;
            hi = p->cell_border;
        }
        gfx_round_rect(fb, sx, sy, SG_VOICE_W, SG_VOICE_H, 5, fill, border);

        str_copy(buf, "V");
        str_cat_int(buf, i + 1);
        gfx_text(fb, sx + 4, sy + 4, buf, v->active ? hi : p->dim, 1);
        if (v->active) {
            str_copy(buf, "");
            str_cat_int(buf, v->vel);
            gfx_text_right(fb, sx + SG_VOICE_W - 4, sy + 4, buf, p->dim, 1);
            game_midi_name(v->midi, buf);
            gfx_text_center(fb, sx + SG_VOICE_W / 2, sy + 13, buf, hi, 1);
        } else {
            gfx_text_center(fb, sx + SG_VOICE_W / 2, sy + 13, "---", p->dim, 1);
        }
        for (k = 0; k < 7; k++) {
            int y = sy + 24 + (6 - k) * 5;
            uint16_t c;
            if (k < segs) c = (k == segs - 1) ? hi : body;
            else c = p->bg;
            gfx_fill_round_rect(fb, sx + (SG_VOICE_W - 24) / 2, y, 24, 4, 1, c);
        }
    }

    /* hints */
    gfx_text_center(fb, 128, 166, "TAP THE TIMELINE TO SEEK", p->dim, 1);
    gfx_text_center(fb, 128, 177, "RESTART / LOOP / SOUND / EXIT", p->dim, 1);
}

void game_render_bottom(const Game *g, uint16_t *fb)
{
    const BotPal *p = bot_pal(g);
    int i, t, s;
    int eff = game_effective_bpm(g);

    if (g->song_mode) {
        render_bottom_song(g, fb, p);
        return;
    }

    gfx_clear(fb, p->bg);

    /* top toolbar */
    gfx_fill_rect(fb, 0, 0, SCREEN_W, 23, p->topbar);
    gfx_hline(fb, 0, SCREEN_W - 1, 23, p->line_hi);

    /* PLAY / STOP */
    if (g->playing) {
        draw_key(fb, BTN_PLAY_X, BTN_PLAY_Y, BTN_PLAY_W, BTN_PLAY_H,
                 p->stop_btn, p->stop_border, PIX15(31, 22, 22));
        gfx_text_center(fb, BTN_PLAY_X + BTN_PLAY_W / 2, BTN_PLAY_Y + 7, "STOP", p->text, 1);
    } else {
        draw_key(fb, BTN_PLAY_X, BTN_PLAY_Y, BTN_PLAY_W, BTN_PLAY_H,
                 p->play_btn, p->play_border, p->accent_hi);
        gfx_text_center(fb, BTN_PLAY_X + BTN_PLAY_W / 2, BTN_PLAY_Y + 7, "PLAY", p->text, 1);
    }

    /* BPM - [value] + */
    draw_key(fb, BTN_BPM_MINUS_X, BTN_PLAY_Y, BTN_BPM_MINUS_W, BTN_PLAY_H,
             p->btn, p->btn_border, p->btn_hi);
    gfx_text_center(fb, BTN_BPM_MINUS_X + BTN_BPM_MINUS_W / 2, BTN_PLAY_Y + 5, "-", p->text, 2);
    draw_key(fb, BTN_BPM_PLUS_X, BTN_PLAY_Y, BTN_BPM_PLUS_W, BTN_PLAY_H,
             p->btn, p->btn_border, p->btn_hi);
    gfx_text_center(fb, BTN_BPM_PLUS_X + BTN_BPM_PLUS_W / 2, BTN_PLAY_Y + 5, "+", p->text, 2);

    gfx_round_rect(fb, BPM_BOX_X, BTN_PLAY_Y, BPM_BOX_W, BTN_PLAY_H, 4,
                   g->turbo ? PIX15(22, 14, 3) : PIX15(1, 2, 5),
                   g->turbo ? p->gold_hi : p->accent_dim);
    {
        char buf[SBUF_CAP];
        uint16_t col = g->turbo ? p->gold_hi : ((g->bpm == 42) ? p->gold_hi : p->text);
        str_copy(buf, "");
        str_cat_int(buf, eff);
        gfx_text_center(fb, BPM_BOX_X + BPM_BOX_W / 2, BTN_PLAY_Y + 5, buf, col, 2);
    }

    /* pattern A-D buttons */
    for (i = 0; i < NUM_PATTERNS; i++) {
        int x = BTN_PAT_X0 + i * BTN_PAT_STRIDE;
        char buf[2];
        buf[0] = (char)('A' + i);
        buf[1] = 0;
        if (i == g->cur_pattern) {
            draw_key(fb, x, BTN_PAT_Y, BTN_PAT_W, BTN_PAT_H, p->accent, p->accent_hi, p->accent_hi);
            gfx_text_center(fb, x + BTN_PAT_W / 2, BTN_PAT_Y + 5, buf, p->dark, 2);
        } else {
            draw_key(fb, x, BTN_PAT_Y, BTN_PAT_W, BTN_PAT_H, p->btn, p->btn_border, p->btn_hi);
            gfx_text_center(fb, x + BTN_PAT_W / 2, BTN_PAT_Y + 5, buf, p->text, 2);
        }
    }

    /* step numbers */
    for (i = 0; i < NUM_STEPS; i++) {
        int cx = GRID_X0 + i * (CELL_W + CELL_GAP_X) + CELL_W / 2;
        char buf[4];
        uint16_t col;
        str_copy(buf, "");
        str_cat_int(buf, i + 1);
        if (g->playing && i == g->step_pos) {
            col = p->text;
            gfx_hline(fb, cx - 3, cx + 3, 32, p->accent_hi);
        } else if ((i % 4) == 0) {
            col = p->accent;
        } else {
            col = p->dim;
        }
        gfx_text_center(fb, cx, 25, buf, col, 1);
    }

    /* glowing playhead lane behind the current column */
    if (g->playing) {
        int lx = GRID_X0 + g->step_pos * (CELL_W + CELL_GAP_X) - 1;
        gfx_fill_rect(fb, lx, 33, CELL_W + 2, 115, gfx_mix(p->bg, p->accent, 5));
    }

    /* track labels + 4x16 grid */
    for (t = 0; t < NUM_TRACKS; t++) {
        int ry = GRID_Y0 + t * (CELL_H + CELL_GAP_Y);
        gfx_text(fb, 2, ry + 10, game_track_name(t), TRACK_HI[t], 1);

        for (s = 0; s < NUM_STEPS; s++) {
            int x = GRID_X0 + s * (CELL_W + CELL_GAP_X);
            int y = ry;
            uint8_t c = g->cells[g->cur_pattern][t][s];
            int on = CELL_ON(c);
            int accent = CELL_ACCENT(c);
            int note = CELL_NOTE(c);
            int is_cur = (t == g->cur_track && s == g->cur_step);
            int is_beat = ((s % 4) == 0);
            uint16_t fill = on ? (accent ? TRACK_HI[t] : TRACK_BODY[t])
                               : (is_beat ? p->cell_beat : p->cell_off);
            uint16_t bord = on ? TRACK_HI[t] : p->cell_border;

            gfx_round_rect(fb, x, y, CELL_W, CELL_H, 3, fill, bord);

            if (on && !accent) gfx_hline(fb, x + 3, x + 8, y + 2, TRACK_HI[t]);
            if (on && accent) {
                gfx_fill_rect(fb, x + 8, y + 3, 2, 2, p->white);
            }

            if (t == TRACK_LEAD) {
                int bh = 3 + note;
                char db[2];
                db[0] = (char)('0' + note);
                db[1] = 0;
                gfx_fill_rect(fb, x + 5, y + 13 - bh, 2, bh,
                              on ? p->dark : TRACK_DARK[t]);
                gfx_text(fb, x + 3, y + 15, db, on ? p->dark : TRACK_DARK[t], 1);
            }

            if (is_cur) {
                /* white halo outside + dark inset line so the cursor reads on
                 * both dark OFF cells and bright ON cells */
                gfx_round_rect_line(fb, x - 1, y - 1, CELL_W + 2, CELL_H + 2, 4, p->white);
                gfx_round_rect_line(fb, x + 1, y + 1, CELL_W - 2, CELL_H - 2, 2, p->dark);
            }
        }
    }

    /* row 1: preset / clear / save / load / SONG (v1.1 full MIDI player) */
    draw_key(fb, BTN_PRESET_X, CTRL_Y1, BTN_PRESET_W, CTRL_H, p->btn, p->btn_border, p->btn_hi);
    label2(fb, BTN_PRESET_X + 6, CTRL_Y1, "PRESET", game_preset_name(g->preset), p->dim, p->text);

    draw_key(fb, BTN_CLEAR_X, CTRL_Y1, BTN_CLEAR_W, CTRL_H, p->clear_btn, p->clear_border, PIX15(31, 22, 22));
    gfx_text_center(fb, BTN_CLEAR_X + BTN_CLEAR_W / 2, CTRL_Y1 + 7, "CLEAR", p->text, 1);

    draw_key(fb, BTN_SAVE_X, CTRL_Y1, BTN_SAVE_W, CTRL_H, p->save_btn, p->save_border, p->accent_hi);
    gfx_text_center(fb, BTN_SAVE_X + BTN_SAVE_W / 2, CTRL_Y1 + 7, "SAVE", p->text, 1);

    draw_key(fb, BTN_LOAD_X, CTRL_Y1, BTN_LOAD_W, CTRL_H, p->load_btn, p->load_border, PIX15(20, 30, 46));
    gfx_text_center(fb, BTN_LOAD_X + BTN_LOAD_W / 2, CTRL_Y1 + 7, "LOAD", p->text, 1);

    draw_key(fb, BTN_SONG_X, BTN_SONG_Y, BTN_SONG_W, BTN_SONG_H, p->play_btn, p->play_border, p->accent_hi);
    gfx_text_center(fb, BTN_SONG_X + BTN_SONG_W / 2, BTN_SONG_Y + 7, "SONG", p->text, 1);

    /* row 2: wave / note / sound / 420 */
    draw_key(fb, BTN_WAVE_X, CTRL_Y2, BTN_WAVE_W, CTRL_H, p->wave_btn, p->wave_border, PIX15(26, 20, 44));
    label2(fb, BTN_WAVE_X + 6, CTRL_Y2, "WAVE", game_wave_name(g->wave), p->dim, p->text);

    {
        uint8_t lc = g->cells[g->cur_pattern][TRACK_LEAD][g->cur_step];
        draw_key(fb, BTN_NOTE_X, CTRL_Y2, BTN_NOTE_W, CTRL_H, p->note_btn, p->note_border, PIX15(18, 36, 36));
        label2(fb, BTN_NOTE_X + 6, CTRL_Y2, "NOTE", game_note_name(CELL_NOTE(lc)), p->dim, p->text);
    }

    draw_key(fb, BTN_SOUND_X, CTRL_Y2, BTN_SOUND_W, CTRL_H, p->btn, p->btn_border, p->btn_hi);
    label2(fb, BTN_SOUND_X + 6, CTRL_Y2, "SOUND", g->sound_on ? "ON" : "OFF",
           p->dim, g->sound_on ? p->accent_hi : PIX15(31, 10, 10));

    if (g->turbo_unlocked) {
        if (g->turbo) {
            draw_key(fb, BTN_420_X, CTRL_Y2, BTN_420_W, CTRL_H, p->gold_hi, p->white, p->white);
            gfx_text_center(fb, BTN_420_X + BTN_420_W / 2, CTRL_Y2 + 4, "420", p->dark, 2);
        } else {
            draw_key(fb, BTN_420_X, CTRL_Y2, BTN_420_W, CTRL_H, PIX15(24, 16, 4), p->gold, p->gold);
            gfx_text_center(fb, BTN_420_X + BTN_420_W / 2, CTRL_Y2 + 4, "420", p->gold_hi, 2);
        }
    } else {
        draw_key(fb, BTN_420_X, CTRL_Y2, BTN_420_W, CTRL_H, p->btn, p->btn_border, p->btn_hi);
        gfx_text_center(fb, BTN_420_X + BTN_420_W / 2, CTRL_Y2 + 7, "???", p->dim, 1);
    }
}
