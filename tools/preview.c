/*
 * tools/preview.c - host-side screenshot + automated test harness for
 * TREVOR BEAT DS
 *
 * Builds the exact same game.c / gfx.c that goes into the NDS ROM, drives the
 * sequencer with scripted inputs, dumps 256x384 (top+bottom) PPM screenshots
 * and runs logic / timing / save / fuzz checks.
 *
 *   zig cc -O2 -Wall -Wextra -Werror -o preview tools/preview.c source/game.c source/gfx.c
 *   ./preview checks        -> automated logic / timing / save / bounds tests
 *   ./preview shots [dir]   -> writes NN_name.ppm dual-screen screenshots
 *   ./preview fuzz [frames] -> random input fuzz + render invariant check
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../source/game.h"

static uint16_t top_fb[SCREEN_W * SCREEN_H];
static uint16_t bot_fb[SCREEN_W * SCREEN_H];
static const char *g_outdir = "shots";
static int g_shot_no = 0;

/* ------------------------------------------------------------------ utils */

static void fail(const char *msg)
{
    printf("CHECK FAILED: %s\n", msg);
    exit(3);
}

static void check(int cond, const char *msg)
{
    if (!cond) fail(msg);
    printf("check ok: %s\n", msg);
}

static void save_ppm(const char *path)
{
    FILE *f = fopen(path, "wb");
    int s, i;
    if (!f) { perror(path); exit(1); }
    fprintf(f, "P6\n%d %d\n255\n", SCREEN_W, SCREEN_H * 2);
    for (s = 0; s < 2; s++) {
        const uint16_t *fb = s == 0 ? top_fb : bot_fb;
        for (i = 0; i < SCREEN_W * SCREEN_H; i++) {
            uint16_t c = fb[i];
            int r = c & 31, g = (c >> 5) & 31, b = (c >> 10) & 31;
            unsigned char px[3];
            if (!(c & 0x8000)) { r = g = b = 0; }
            px[0] = (unsigned char)((r * 255) / 31);
            px[1] = (unsigned char)((g * 255) / 31);
            px[2] = (unsigned char)((b * 255) / 31);
            fwrite(px, 1, 3, f);
        }
    }
    fclose(f);
}

static void step(Game *g, uint16_t down, uint16_t held, int touch, int tdown, int tx, int ty)
{
    GameInput in;
    in.keys_down = down;
    in.keys_held = held;
    in.touch = (uint8_t)touch;
    in.touch_down = (uint8_t)tdown;
    in.tx = tx;
    in.ty = ty;
    game_update(g, &in);
}

static void idle(Game *g, int frames)
{
    int i;
    for (i = 0; i < frames; i++) step(g, 0, 0, 0, 0, 0, 0);
}

static void key(Game *g, uint16_t k)
{
    step(g, k, k, 0, 0, 0, 0);
}

static void touch_down(Game *g, int x, int y)
{
    step(g, 0, 0, 1, 1, x, y);
}

static void touch_up(Game *g, int x, int y)
{
    step(g, 0, 0, 0, 0, x, y);
}

static void tap(Game *g, int x, int y)
{
    touch_down(g, x, y);
    touch_up(g, x, y);
}

static int cell_x(int s) { return GRID_X0 + s * (CELL_W + CELL_GAP_X); }
static int cell_y(int t) { return GRID_Y0 + t * (CELL_H + CELL_GAP_Y); }
static int cell_cx(int s) { return cell_x(s) + CELL_W / 2; }
static int cell_cy(int t) { return cell_y(t) + CELL_H / 2; }

static int has_trig(const Game *g, int kind, int note)
{
    int i;
    for (i = 0; i < g->trig_n; i++) {
        if (g->trig[i].kind != kind) continue;
        if (note < 0 || g->trig[i].note == note) return 1;
    }
    return 0;
}

static int strig_has(const Game *g, int kind, int slot, int midi)
{
    int i;
    for (i = 0; i < g->strig_n; i++) {
        if (g->strig[i].kind != kind) continue;
        if (slot >= 0 && g->strig[i].slot != slot) continue;
        if (midi >= 0 && g->strig[i].midi != midi) continue;
        return 1;
    }
    return 0;
}

static int strig_count(const Game *g, int kind)
{
    int i, n = 0;
    for (i = 0; i < g->strig_n; i++)
        if (g->strig[i].kind == kind) n++;
    return n;
}

static int song_lower_bound(int frame)
{
    int lo = 0, hi = game_song_event_count();
    while (lo < hi) {
        int mid = (lo + hi) / 2;
        if ((int)game_song_event(mid)->frame < frame) lo = mid + 1;
        else hi = mid;
    }
    return lo;
}

static int voice_has_midi(const Game *g, int midi)
{
    int i;
    for (i = 0; i < SONG_VOICES; i++)
        if (g->song_v[i].active && g->song_v[i].midi == midi) return 1;
    return 0;
}

static int count_on(const Game *g, int pat, int track)
{
    int s, n = 0;
    for (s = 0; s < NUM_STEPS; s++)
        if (CELL_ON(g->cells[pat][track][s])) n++;
    return n;
}

static int count_all_on(const Game *g, int pat)
{
    int t, n = 0;
    for (t = 0; t < NUM_TRACKS; t++) n += count_on(g, pat, t);
    return n;
}

/* hold X or Y until normal BPM reaches target (steps are 1 per press) */
static void set_bpm_via_hold(Game *g, int target)
{
    int guard = 0;
    uint16_t k;
    if (g->bpm == target && !g->turbo) return;
    k = (target < g->bpm || g->turbo) ? GK_X : GK_Y;
    while ((g->bpm != target || g->turbo) && guard++ < 3000) {
        step(g, (guard == 1) ? k : 0, k, 0, 0, 0, 0);
    }
    step(g, 0, 0, 0, 0, 0, 0); /* release */
    if (g->bpm != target) {
        printf("set_bpm_via_hold failed: bpm=%d target=%d\n", g->bpm, target);
        exit(4);
    }
}

static void verify_pixels_opaque(const uint16_t *fb, const char *where)
{
    int i, distinct = 0;
    uint16_t seen[256];
    for (i = 0; i < SCREEN_W * SCREEN_H; i++) {
        int k;
        if (!(fb[i] & 0x8000)) {
            printf("transparent pixel at %d in %s\n", i, where);
            exit(5);
        }
        for (k = 0; k < distinct; k++) if (seen[k] == fb[i]) break;
        if (k == distinct && distinct < 256) seen[distinct++] = fb[i];
    }
    if (distinct < 8) {
        printf("render too flat (%d colours) in %s\n", distinct, where);
        exit(5);
    }
}

static void render_check(const Game *g)
{
    game_render_top(g, top_fb);
    game_render_bottom(g, bot_fb);
    verify_pixels_opaque(top_fb, "top");
    verify_pixels_opaque(bot_fb, "bottom");
}

static void shot(Game *g, const char *name)
{
    char path[512];
    game_render_top(g, top_fb);
    game_render_bottom(g, bot_fb);
    verify_pixels_opaque(top_fb, name);
    verify_pixels_opaque(bot_fb, name);
    g_shot_no++;
    snprintf(path, sizeof path, "%s/%02d_%s.ppm", g_outdir, g_shot_no, name);
    save_ppm(path);
    printf("shot %s\n", path);
}

/* ============================================================ scripted shots */

static void run_shots(void)
{
    Game g;
    int i;

    /* ---------- 01: clean stopped MINT GROOVE ---------- */
    game_init(&g);
    g.save_available = 1;
    idle(&g, 5);
    shot(&g, "stopped_mint_groove");

    /* ---------- 02: MINT GROOVE playing, full 4-track hit at step 4 ---------- */
    key(&g, GK_START);
    {
        int guard = 0;
        while (g.step_pos != 4 && guard++ < 400) step(&g, 0, 0, 0, 0, 0, 0);
    }
    g.toast_t = 0;
    shot(&g, "mint_groove_playing");

    /* ---------- 03: head-bobbing mid-beat at step 6 ---------- */
    {
        int guard = 0;
        while (g.step_pos != 6 && guard++ < 400) step(&g, 0, 0, 0, 0, 0, 0);
    }
    g.toast_t = 0;
    shot(&g, "mint_groove_bobbing");

    /* ---------- 04: BPM 42 hint (gold digits + TAP ME!) ---------- */
    set_bpm_via_hold(&g, 42);
    /* keep playing, land on a nice step */
    {
        int guard = 0;
        while (g.step_pos != 4 && guard++ < 400) step(&g, 0, 0, 0, 0, 0, 0);
    }
    shot(&g, "bpm42_hint");

    /* ---------- 05: 420 TURBO unlock via tapping the BPM box ---------- */
    touch_down(&g, BPM_BOX_X + BPM_BOX_W / 2, BTN_PLAY_Y + BTN_PLAY_H / 2);
    touch_up(&g, BPM_BOX_X + BPM_BOX_W / 2, BTN_PLAY_Y + BTN_PLAY_H / 2);
    shot(&g, "420_turbo_unlocked");

    /* ---------- 06: gold 420 TURBO full-blast, toast faded ---------- */
    {
        int guard = 0;
        while ((g.toast_t > 0 || g.step_pos != 4) && guard++ < 600) step(&g, 0, 0, 0, 0, 0, 0);
    }
    shot(&g, "420_turbo_gold");

    /* ---------- 07: DERBY RUN, pattern B, playing ---------- */
    game_init(&g);
    g.save_available = 1;
    key(&g, GK_SELECT);          /* DERBY RUN */
    key(&g, GK_R);               /* pattern B */
    step(&g, 0, 0, 0, 0, 0, 0);
    key(&g, GK_START);
    {
        int guard = 0;
        while (g.step_pos != 4 && guard++ < 400) step(&g, 0, 0, 0, 0, 0, 0);
    }
    g.toast_t = 0;
    shot(&g, "derby_run_playing");

    /* ---------- 08: CHIP BOSS, pattern D, playing ---------- */
    game_init(&g);
    g.save_available = 1;
    key(&g, GK_SELECT);
    key(&g, GK_SELECT);          /* CHIP BOSS */
    key(&g, GK_R);
    key(&g, GK_R);
    key(&g, GK_R);               /* pattern D */
    step(&g, 0, 0, 0, 0, 0, 0);
    key(&g, GK_START);
    {
        int guard = 0;
        while (g.step_pos != 4 && guard++ < 400) step(&g, 0, 0, 0, 0, 0, 0);
    }
    g.toast_t = 0;
    shot(&g, "chip_boss_playing");

    /* ---------- 08b: JUMP DASH arcade bonus preset, playing ---------- */
    game_init(&g);
    g.save_available = 1;
    key(&g, GK_SELECT);
    key(&g, GK_SELECT);
    key(&g, GK_SELECT);          /* JUMP DASH */
    step(&g, 0, 0, 0, 0, 0, 0);
    key(&g, GK_START);
    {
        int guard = 0;
        while (g.step_pos != 4 && guard++ < 400) step(&g, 0, 0, 0, 0, 0, 0);
    }
    g.toast_t = 0;
    shot(&g, "jump_dash_playing");

    /* ---------- 09: editing a LEAD note (cursor + NOTE toast) ---------- */
    game_init(&g);
    g.save_available = 1;
    idle(&g, 3);
    key(&g, GK_RIGHT);
    key(&g, GK_RIGHT);
    key(&g, GK_DOWN);
    key(&g, GK_DOWN);
    key(&g, GK_DOWN);            /* cursor on LEAD row, step 3 (index 2) */
    step(&g, 0, 0, 0, 0, 0, 0);
    key(&g, GK_B);               /* cycles note + shows NOTE toast */
    shot(&g, "edit_lead_note");

    /* ---------- 10: SAVED! toast ---------- */
    step(&g, 0, 0, 0, 0, 0, 0);
    tap(&g, BTN_SAVE_X + BTN_SAVE_W / 2, CTRL_Y1 + CTRL_H / 2);
    game_save_done(&g, 1, 1);
    shot(&g, "saved_toast");

    /* ---------- 11: EMPTY preset ---------- */
    game_init(&g);
    g.save_available = 1;
    for (i = 0; i < 4; i++) key(&g, GK_SELECT);
    step(&g, 0, 0, 0, 0, 0, 0);
    g.toast_t = 0;
    shot(&g, "empty_preset");

    /* ---------- 12: live pattern switch while playing ---------- */
    game_init(&g);
    g.save_available = 1;
    key(&g, GK_START);
    idle(&g, 4);
    key(&g, GK_R);
    step(&g, 0, 0, 0, 0, 0, 0);
    shot(&g, "pattern_switch_toast");

    /* ---------- 13: v1.1.2 SONG mode: clean 3 voices firing together (0:02) ---------- */
    game_init(&g);
    g.save_available = 1;
    touch_down(&g, BTN_SONG_X + BTN_SONG_W / 2, BTN_SONG_Y + BTN_SONG_H / 2);
    touch_up(&g, BTN_SONG_X + BTN_SONG_W / 2, BTN_SONG_Y + BTN_SONG_H / 2);
    {
        int guard = 0;
        while (g.song_pos < 142 && guard++ < 1000) step(&g, 0, 0, 0, 0, 0, 0);
    }
    g.toast_t = 0;
    shot(&g, "song_mode_clean_voices");

    /* ---------- 14: SONG mode halfway through (01:22 / 02:45) ---------- */
    game_init(&g);
    g.save_available = 1;
    touch_down(&g, BTN_SONG_X + BTN_SONG_W / 2, BTN_SONG_Y + BTN_SONG_H / 2);
    touch_up(&g, BTN_SONG_X + BTN_SONG_W / 2, BTN_SONG_Y + BTN_SONG_H / 2);
    {
        int guard = 0;
        while (g.song_pos < 4972 && guard++ < 6000) step(&g, 0, 0, 0, 0, 0, 0);
    }
    g.toast_t = 0;
    shot(&g, "song_mode_halfway");

    /* ---------- 15: SONG mode paused with STOP ---------- */
    {
        int guard = 0;
        while (g.song_pos < 5973 && guard++ < 2000) step(&g, 0, 0, 0, 0, 0, 0);
    }
    g.toast_t = 0;
    shot(&g, "song_mode_late");
    key(&g, GK_START);           /* pause */
    g.toast_t = 0;
    idle(&g, 2);
    shot(&g, "song_mode_paused");
}

/* ============================================================ logic checks */

static void run_checks(void)
{
    Game g;
    int i, t, s;

    /* ---------------- 1. init defaults + preset data ---------------- */
    game_init(&g);
    check(g.cur_pattern == 0 && g.preset == 0 && g.bpm == 120 && g.wave == 1,
          "init: MINT GROOVE preset, pattern A, 120 BPM, 25% wave");
    check(g.playing == 0 && g.turbo == 0 && g.turbo_unlocked == 0 && g.sound_on == 1,
          "init: stopped, normal tempo, 420 locked, sound on");
    check(g.cur_track == 0 && g.cur_step == 0 && g.step_pos == 0 && g.step_acc == 0,
          "init: cursor at KICK step 1, clock at step 0");
    check(game_effective_bpm(&g) == 120, "effective BPM is 120 at init");
    check(strcmp(game_preset_name(0), "MINT GROOVE") == 0 &&
          strcmp(game_preset_name(1), "DERBY RUN") == 0 &&
          strcmp(game_preset_name(2), "CHIP BOSS") == 0 &&
          strcmp(game_preset_name(3), "JUMP DASH") == 0 &&
          strcmp(game_preset_name(4), "EMPTY") == 0,
          "preset names match MINT GROOVE / DERBY RUN / CHIP BOSS / JUMP DASH / EMPTY");
    check(strcmp(game_note_name(0), "C4") == 0 && strcmp(game_note_name(4), "Bb4") == 0 &&
          strcmp(game_note_name(7), "G5") == 0,
          "pentatonic note names span C4..G5");

    /* MINT GROOVE pattern A checks from the preset string table */
    {
        static const int lead_a[8] = { 5, 4, 3, 2, 3, 4, 5, 3 };
        check(count_on(&g, 0, TRACK_KICK) == 4, "MINT GROOVE A: 4 kicks");
        check(count_on(&g, 0, TRACK_SNARE) == 2, "MINT GROOVE A: 2 snares");
        check(count_on(&g, 0, TRACK_HIHAT) == 8, "MINT GROOVE A: 8 hats");
        check(count_on(&g, 0, TRACK_LEAD) == 8, "MINT GROOVE A: 8 lead notes");
        for (i = 0; i < 8; i++) {
            uint8_t c = g.cells[0][TRACK_LEAD][i * 2];
            if (!CELL_ON(c) || CELL_NOTE(c) != lead_a[i]) fail("MINT GROOVE A lead melody notes");
        }
        printf("check ok: MINT GROOVE A lead melody uses the pentatonic sequence\n");
        check(CELL_ON(g.cells[0][TRACK_KICK][0]) && CELL_ON(g.cells[0][TRACK_KICK][4]) &&
              CELL_ON(g.cells[0][TRACK_KICK][8]) && CELL_ON(g.cells[0][TRACK_KICK][12]),
              "MINT GROOVE A: four-on-the-floor kick on steps 1/5/9/13");
        check(CELL_ACCENT(g.cells[0][TRACK_HIHAT][4]) && CELL_ACCENT(g.cells[0][TRACK_HIHAT][12]),
              "MINT GROOVE A: accented offbeat hats on steps 5 and 13");
    }

    /* ---------------- 2. 120 BPM step timing ---------------- */
    {
        static const int exp_frames[17] = { 0, 8, 15, 23, 30, 38, 45, 53, 60, 68, 75, 83, 90, 98, 105, 113, 120 };
        int prev, nt = 0, f;
        int fr[64], st[64];

        key(&g, GK_START);
        check(g.playing == 1 && g.step_pos == 0 && g.step_acc == 0, "START begins playback at step 0");
        check(has_trig(&g, TRIG_KICK, -1) && has_trig(&g, TRIG_LEAD, 5),
              "START triggers step 0 immediately (KICK + LEAD note C5)");
        check(has_trig(&g, TRIG_SFX, SFX_PLAY), "START queues the PLAY blip");
        fr[nt] = 0; st[nt] = 0; nt++;
        prev = g.step_pos;
        for (f = 1; f <= 120; f++) {
            step(&g, 0, 0, 0, 0, 0, 0);
            if (g.step_pos != prev) {
                prev = g.step_pos;
                if (nt < 64) { fr[nt] = f; st[nt] = g.step_pos; nt++; }
            }
        }
        check(nt == 17, "120 BPM: 16 steps complete in exactly 120 frames (2.0 s)");
        for (i = 0; i < 17; i++) {
            if (fr[i] != exp_frames[i]) {
                printf("  trigger %d at frame %d (expected %d)\n", i, fr[i], exp_frames[i]);
                fail("120 BPM trigger frames match 8/7-frame alternation");
            }
            if (st[i] != (i % 16)) fail("120 BPM steps progress 0..15 then wrap to 0");
        }
        printf("check ok: 120 BPM trigger frames 0,8,15,23,...,120 and step order 0..15,0\n");
        check(g.step_acc == 0, "120 BPM: accumulator lands exactly on 0 after 16 steps");
    }

    /* ---------------- 3. 60 BPM timing ---------------- */
    {
        int count = 0, prev, f;
        key(&g, GK_START); /* stop */
        check(g.playing == 0 && g.step_pos == 0 && g.step_acc == 0, "START stops playback and resets clock");
        set_bpm_via_hold(&g, 60);
        check(g.bpm == 60 && !g.turbo && game_effective_bpm(&g) == 60, "holding X sets BPM to 60");
        key(&g, GK_START); /* start at 60 */
        prev = g.step_pos;
        for (f = 1; f <= 240; f++) {
            step(&g, 0, 0, 0, 0, 0, 0);
            if (g.step_pos != prev) { prev = g.step_pos; count++; }
        }
        check(count == 16 && g.step_pos == 0 && g.step_acc == 0,
              "60 BPM: 16 steps take 240 frames (15 frames per step)");
        key(&g, GK_START); /* stop */
    }

    /* ---------------- 4. BPM clamps ---------------- */
    {
        int before;
        game_init(&g);
        for (i = 0; i < 500; i++) step(&g, (i == 0) ? GK_X : 0, GK_X, 0, 0, 0, 0);
        step(&g, 0, 0, 0, 0, 0, 0);
        check(g.bpm == BPM_MIN && g.bpm == 40, "BPM clamps at minimum 40 while holding X");
        before = g.bpm;
        for (i = 0; i < 120; i++) step(&g, (i == 0) ? GK_X : 0, GK_X, 0, 0, 0, 0);
        step(&g, 0, 0, 0, 0, 0, 0);
        check(g.bpm == before, "BPM stays clamped at 40");
        for (i = 0; i < 900; i++) step(&g, (i == 0) ? GK_Y : 0, GK_Y, 0, 0, 0, 0);
        step(&g, 0, 0, 0, 0, 0, 0);
        check(g.bpm == BPM_MAX && g.bpm == 240, "BPM clamps at maximum 240 while holding Y");
    }

    /* ---------------- 5. 420 BPM easter egg & timing ---------------- */
    {
        int prev, count = 0, f;
        game_init(&g);
        set_bpm_via_hold(&g, 42);
        check(g.bpm == 42 && g.turbo == 0 && g.turbo_unlocked == 0,
              "normal BPM reaches 42 (turbo still locked)");
        check(strcmp(g.toast, "42?? TAP BPM!") == 0 || g.toast_t > 0,
              "BPM 42 shows the TAP BPM hint toast");
        /* tapping BPM box at other bpm does nothing yet */
        game_init(&g);
        touch_down(&g, BPM_BOX_X + BPM_BOX_W / 2, BTN_PLAY_Y + 10);
        check(g.turbo == 0 && g.turbo_unlocked == 0, "BPM box tap at 120 does not unlock 420");
        touch_up(&g, BPM_BOX_X + BPM_BOX_W / 2, BTN_PLAY_Y + 10);
        set_bpm_via_hold(&g, 42);
        touch_down(&g, BPM_BOX_X + BPM_BOX_W / 2, BTN_PLAY_Y + 10);
        check(g.turbo == 1 && g.turbo_unlocked == 1 && game_effective_bpm(&g) == 420,
              "BPM 42 + BPM box tap unlocks and enters 420 BPM TURBO");
        check(strcmp(g.toast, "420 BPM!!") == 0, "420 unlock shows the 420 BPM!! toast");
        check(has_trig(&g, TRIG_SFX, SFX_420), "420 unlock queues the golden fanfare");
        touch_up(&g, BPM_BOX_X + BPM_BOX_W / 2, BTN_PLAY_Y + 10);

        /* 420 BPM timing: 60 frames = 28 steps exactly */
        key(&g, GK_START); /* start playing in turbo */
        prev = g.step_pos;
        for (f = 1; f <= 60; f++) {
            step(&g, 0, 0, 0, 0, 0, 0);
            if (g.step_pos != prev) { prev = g.step_pos; count++; }
        }
        check(count == 28, "420 BPM: 28 steps fire in 60 frames (2.142857 frames/step)");
        check(g.step_pos == 12 && g.step_acc == 0,
              "420 BPM: after 60 frames step index is 12 and accumulator is 0");
        key(&g, GK_START); /* stop */

        /* tapping the BPM box again leaves turbo and restores BPM 42 */
        touch_down(&g, BPM_BOX_X + BPM_BOX_W / 2, BTN_PLAY_Y + 10);
        check(g.turbo == 0 && game_effective_bpm(&g) == 42, "BPM box tap again exits TURBO back to BPM 42");
        touch_up(&g, BPM_BOX_X + BPM_BOX_W / 2, BTN_PLAY_Y + 10);

        /* unlocked 420 button toggles turbo from any BPM */
        set_bpm_via_hold(&g, 100);
        touch_down(&g, BTN_420_X + BTN_420_W / 2, CTRL_Y2 + CTRL_H / 2);
        check(g.turbo == 1 && game_effective_bpm(&g) == 420, "unlocked 420 button enters TURBO from BPM 100");
        touch_up(&g, BTN_420_X + BTN_420_W / 2, CTRL_Y2 + CTRL_H / 2);
        touch_down(&g, BTN_420_X + BTN_420_W / 2, CTRL_Y2 + CTRL_H / 2);
        check(g.turbo == 0 && game_effective_bpm(&g) == 100, "unlocked 420 button exits TURBO back to BPM 100");
        touch_up(&g, BTN_420_X + BTN_420_W / 2, CTRL_Y2 + CTRL_H / 2);

        /* X/Y +/- while in turbo exits turbo and adjusts the normal BPM */
        touch_down(&g, BTN_420_X + BTN_420_W / 2, CTRL_Y2 + CTRL_H / 2);
        touch_up(&g, BTN_420_X + BTN_420_W / 2, CTRL_Y2 + CTRL_H / 2);
        check(g.turbo == 1, "TURBO re-entered for +/- test");
        step(&g, GK_X, GK_X, 0, 0, 0, 0);
        step(&g, 0, 0, 0, 0, 0, 0);
        check(g.turbo == 0 && g.bpm == 99, "X (BPM -) in TURBO exits TURBO and drops BPM 100 -> 99");

        /* X+Y combo unlock on a fresh game */
        game_init(&g);
        step(&g, GK_X | GK_Y, GK_X | GK_Y, 0, 0, 0, 0);
        check(g.turbo == 1 && g.turbo_unlocked == 1, "X+Y combo unlocks 420 TURBO from any BPM");
        idle(&g, 2);
        step(&g, GK_X | GK_Y, GK_X | GK_Y, 0, 0, 0, 0);
        check(g.turbo == 0, "X+Y combo again exits TURBO");
        idle(&g, 2);
        check(g.bpm == 120, "combo did not change normal BPM (still 120)");
    }

    /* ---------------- 6. pattern switching ---------------- */
    {
        game_init(&g);
        check(g.cur_pattern == 0, "pattern starts at A");
        key(&g, GK_R);
        check(g.cur_pattern == 1 && strcmp(g.toast, "PATTERN B") == 0, "R switches to pattern B live");
        key(&g, GK_R); key(&g, GK_R);
        check(g.cur_pattern == 3, "R R reaches pattern D");
        key(&g, GK_R);
        check(g.cur_pattern == 0, "R wraps D -> A");
        key(&g, GK_L);
        check(g.cur_pattern == 3, "L wraps A -> D");
        key(&g, GK_L);
        check(g.cur_pattern == 2, "L goes D -> C");
        tap(&g, BTN_PAT_X0 + BTN_PAT_STRIDE + BTN_PAT_W / 2, BTN_PAT_Y + BTN_PAT_H / 2);
        check(g.cur_pattern == 1, "PAT B touch button selects pattern B");

        /* live switch while playing: A step 4 has KICK, B step 4 does not;
         * A step 3 is silent, B step 3 has a KICK. */
        game_init(&g);
        key(&g, GK_START); /* step 0 */
        idle(&g, 23);      /* step 4 (index 3) triggers at frame 23 */
        check(g.step_pos == 3 && has_trig(&g, TRIG_KICK, -1) == 0, "MINT A step index 3 is silent");

        game_init(&g);
        key(&g, GK_START); /* step 0 */
        idle(&g, 21);      /* frames 1..21: steps 1 and 2 fired, step 3 is next */
        key(&g, GK_R);     /* frame 22: switch A -> B before step index 3 */
        idle(&g, 1);       /* frame 23: step index 3 triggers with pattern B */
        check(g.cur_pattern == 1 && g.step_pos == 3 && has_trig(&g, TRIG_KICK, -1) == 1,
              "live pattern switch: pattern B step index 3 fires its KICK");
    }

    /* ---------------- 7. preset loading ---------------- */
    {
        game_init(&g);
        key(&g, GK_SELECT);
        check(g.preset == 1 && g.bpm == 140 && g.wave == 2 && g.cur_pattern == 0,
              "SELECT loads preset 2: DERBY RUN, 140 BPM, 50% wave, pattern A");
        check(strcmp(g.toast, "LOADED DERBY RUN") == 0, "preset load shows LOADED toast");
        check(CELL_ON(g.cells[0][TRACK_SNARE][2]) && CELL_ON(g.cells[0][TRACK_SNARE][6]) &&
              CELL_ON(g.cells[0][TRACK_SNARE][10]) && CELL_ON(g.cells[0][TRACK_SNARE][14]),
              "DERBY RUN A snare gallops on steps 3/7/11/15");
        check(count_on(&g, 0, TRACK_KICK) == 4 && count_on(&g, 0, TRACK_HIHAT) >= 8,
              "DERBY RUN A has kicks and hats");

        key(&g, GK_SELECT);
        check(g.preset == 2 && g.bpm == 160 && g.wave == 0, "SELECT loads preset 3: CHIP BOSS, 160 BPM, 12% wave");
        for (i = 0; i < 8; i++) {
            uint8_t c = g.cells[2][TRACK_LEAD][i * 2];
            if (!CELL_ON(c) || CELL_NOTE(c) != i) fail("CHIP BOSS pattern C lead scale 0..7");
        }
        printf("check ok: CHIP BOSS pattern C walks the 8-note pentatonic scale\n");

        key(&g, GK_SELECT);
        check(g.preset == 3 && g.bpm == 136 && g.wave == 2, "SELECT loads preset 4: JUMP DASH, 136 BPM, 50% wave");
        check(strcmp(g.toast, "LOADED JUMP DASH") == 0, "JUMP DASH preset load shows LOADED toast");
        {
            static const int jd_a[16] = { 6,6,6,6, 7,7, 5,5, 6,6, 5,5, 6,6, 5,4 };
            int ok = 1;
            for (i = 0; i < 16; i++) {
                uint8_t c = g.cells[0][TRACK_LEAD][i];
                if (!CELL_ON(c) || CELL_NOTE(c) != jd_a[i]) ok = 0;
            }
            check(ok, "JUMP DASH A lead follows the mapped FFT hook contour 6-6-6-6 7-7 5-5 6-6 5-5 6-6 5-4");
        }
        check(count_on(&g, 0, TRACK_KICK) == 6 && count_on(&g, 0, TRACK_SNARE) == 2 &&
              count_on(&g, 0, TRACK_HIHAT) == 8 && count_on(&g, 0, TRACK_LEAD) == 16,
              "JUMP DASH A has bouncy kick/snare/hats and a 16th-note lead hook");
        check(CELL_ACCENT(g.cells[0][TRACK_HIHAT][2]) && CELL_ACCENT(g.cells[0][TRACK_HIHAT][6]) &&
              CELL_ACCENT(g.cells[0][TRACK_HIHAT][10]) && CELL_ACCENT(g.cells[0][TRACK_HIHAT][14]),
              "JUMP DASH A accents the offbeat hats");
        {
            int p2, okt = 1;
            for (p2 = 0; p2 < NUM_PATTERNS; p2++)
                if (count_on(&g, p2, TRACK_LEAD) < 16) okt = 0;
            check(okt, "JUMP DASH has full lead melodies in all four patterns A-D");
        }

        key(&g, GK_SELECT);
        check(g.preset == 4 && g.bpm == 120 && g.wave == 1, "SELECT loads preset 5: EMPTY, 120 BPM");
        check(count_all_on(&g, 0) == 0 && count_all_on(&g, 1) == 0 &&
              count_all_on(&g, 2) == 0 && count_all_on(&g, 3) == 0, "EMPTY preset has a blank grid");
        key(&g, GK_START);
        key(&g, GK_START);
        check(g.playing == 0, "EMPTY preset play/stop toggles cleanly");

        key(&g, GK_SELECT);
        check(g.preset == 0 && g.bpm == 120 && g.wave == 1, "SELECT wraps back to MINT GROOVE");

        tap(&g, BTN_PRESET_X + BTN_PRESET_W / 2, CTRL_Y1 + CTRL_H / 2);
        check(g.preset == 1 && g.bpm == 140, "PRESET touch button cycles presets");
    }

    /* ---------------- 8. grid touch bounds ---------------- */
    {
        static const int cells[4][2] = { {0,0}, {0,15}, {3,0}, {3,15} };
        game_init(&g);
        for (i = 0; i < 4; i++) {
            int tr = cells[i][0], stp = cells[i][1];
            uint8_t before = g.cells[0][tr][stp];
            uint8_t saved[NUM_PATTERNS][NUM_TRACKS][NUM_STEPS];
            memcpy(saved, g.cells, sizeof saved);
            tap(&g, cell_cx(stp), cell_cy(tr));
            check(g.cur_track == tr && g.cur_step == stp, "cell touch moves the edit cursor");
            check((CELL_ON(g.cells[0][tr][stp]) != 0) != (CELL_ON(before) != 0),
                  "cell touch toggles the tapped cell");
            /* only the tapped cell changed */
            {
                int p2, t2, s2, diffs = 0;
                for (p2 = 0; p2 < NUM_PATTERNS; p2++)
                    for (t2 = 0; t2 < NUM_TRACKS; t2++)
                        for (s2 = 0; s2 < NUM_STEPS; s2++)
                            if (g.cells[p2][t2][s2] != saved[p2][t2][s2]) diffs++;
                if (diffs != 1) fail("cell touch changes exactly one cell");
            }
            tap(&g, cell_cx(stp), cell_cy(tr));
            check(memcmp(g.cells, saved, sizeof saved) == 0, "second tap restores the cell");
        }
        printf("check ok: all four corner cells toggle exactly one cell and restore\n");

        /* gaps and labels do nothing */
        {
            uint8_t saved[NUM_PATTERNS][NUM_TRACKS][NUM_STEPS];
            int ct = g.cur_track, cs = g.cur_step;
            memcpy(saved, g.cells, sizeof saved);
            tap(&g, GRID_X0 - 1, cell_cy(0));           /* track label side */
            tap(&g, cell_x(1) - 1, cell_cy(0));          /* 2px gap between steps 1 and 2 */
            tap(&g, cell_cx(2), cell_y(1) - 1);          /* 3px gap between rows */
            tap(&g, GRID_X0 - 3, GRID_Y0 - 5);           /* above the grid */
            tap(&g, 255, 147);                           /* 1px gap above control row */
            check(memcmp(saved, g.cells, sizeof saved) == 0, "taps in gaps/labels do not toggle cells");
            check(g.cur_track == ct && g.cur_step == cs, "taps in gaps do not move the cursor");
        }

        /* tapping every one of the 64 cells hits it (bounds coverage) */
        game_init(&g);
        for (t = 0; t < NUM_TRACKS; t++) {
            for (s = 0; s < NUM_STEPS; s++) {
                int on0 = CELL_ON(g.cells[0][t][s]);
                tap(&g, cell_x(s) + 1, cell_y(t) + 1);          /* top-left inner corner */
                if (g.cur_track != t || g.cur_step != s || CELL_ON(g.cells[0][t][s]) == on0)
                    fail("top-left inner pixel of every cell is hit");
                tap(&g, cell_x(s) + CELL_W - 1, cell_y(t) + CELL_H - 1); /* bottom-right */
                if (CELL_ON(g.cells[0][t][s]) != on0)
                    fail("bottom-right inner pixel of every cell is hit");
            }
        }
        printf("check ok: 64/64 cells respond at their top-left and bottom-right pixels\n");
    }

    /* ---------------- 9. buttons, keys, cursor ---------------- */
    {
        game_init(&g);

        /* D-pad wrap */
        key(&g, GK_LEFT);
        check(g.cur_step == 15, "LEFT wraps step 1 -> 16");
        key(&g, GK_RIGHT);
        check(g.cur_step == 0, "RIGHT wraps step 16 -> 1");
        key(&g, GK_UP);
        check(g.cur_track == 3, "UP wraps KICK -> LEAD");
        key(&g, GK_DOWN);
        check(g.cur_track == 0, "DOWN wraps LEAD -> KICK");

        /* A toggles + previews the cursor cell */
        key(&g, GK_RIGHT);           /* KICK step 2 (index 1) is off in MINT A */
        step(&g, 0, 0, 0, 0, 0, 0);
        check(g.cur_step == 1 && !CELL_ON(g.cells[0][TRACK_KICK][1]), "cursor on silent KICK step 2");
        key(&g, GK_A);
        check(CELL_ON(g.cells[0][TRACK_KICK][1]) && has_trig(&g, TRIG_KICK, -1),
              "A toggles the cursor cell on and previews the kick");
        key(&g, GK_A);
        check(!CELL_ON(g.cells[0][TRACK_KICK][1]) && has_trig(&g, TRIG_SFX, SFX_OFF),
              "A again toggles it off with an OFF blip");

        /* B on LEAD cycles note; B on drum toggles accent */
        key(&g, GK_DOWN); key(&g, GK_DOWN); key(&g, GK_DOWN); /* -> LEAD row, step 2 */
        {
            int n0 = CELL_NOTE(g.cells[0][TRACK_LEAD][1]);
            key(&g, GK_B);
            check(CELL_NOTE(g.cells[0][TRACK_LEAD][1]) == ((n0 + 1) & 7),
                  "B on LEAD row cycles the note pitch");
            check(has_trig(&g, TRIG_LEAD, (n0 + 1) & 7), "B note cycle previews the new LEAD note");
            for (i = 0; i < 8; i++) key(&g, GK_B);
            check(CELL_NOTE(g.cells[0][TRACK_LEAD][1]) == ((n0 + 1) & 7), "8 B presses wrap the note back");
        }
        key(&g, GK_UP); key(&g, GK_UP); key(&g, GK_UP); /* -> KICK row */
        key(&g, GK_RIGHT); key(&g, GK_RIGHT); key(&g, GK_RIGHT); /* step 5 (index 4) has kick */
        step(&g, 0, 0, 0, 0, 0, 0);
        check(g.cur_track == 0 && g.cur_step == 4 && CELL_ON(g.cells[0][0][4]) &&
              !CELL_ACCENT(g.cells[0][0][4]), "cursor on unaccented KICK step 5");
        key(&g, GK_B);
        check(CELL_ACCENT(g.cells[0][0][4]) == 1 && CELL_ON(g.cells[0][0][4]) == 1,
              "B on drum row toggles accent without changing ON");
        key(&g, GK_B);
        check(CELL_ACCENT(g.cells[0][0][4]) == 0, "B again clears the accent");

        /* touch PLAY / BPM -/+ / PAT / WAVE / NOTE / SOUND / CLEAR */
        tap(&g, BTN_PLAY_X + BTN_PLAY_W / 2, BTN_PLAY_Y + BTN_PLAY_H / 2);
        check(g.playing == 1, "touch PLAY button starts playback");
        tap(&g, BTN_PLAY_X + BTN_PLAY_W / 2, BTN_PLAY_Y + BTN_PLAY_H / 2);
        check(g.playing == 0, "second touch on PLAY/STOP stops playback");

        {
            int b0 = g.bpm;
            tap(&g, BTN_BPM_MINUS_X + BTN_BPM_MINUS_W / 2, BTN_PLAY_Y + 10);
            check(g.bpm == b0 - 1, "touch BPM - lowers BPM by 1");
            tap(&g, BTN_BPM_PLUS_X + BTN_BPM_PLUS_W / 2, BTN_PLAY_Y + 10);
            check(g.bpm == b0, "touch BPM + raises BPM by 1");
        }
        {
            int b0 = g.bpm;
            for (i = 0; i < 200; i++)
                step(&g, 0, 0, 1, (i == 0) ? 1 : 0, BTN_BPM_MINUS_X + 5, BTN_PLAY_Y + 10);
            step(&g, 0, 0, 0, 0, 0, 0);
            check(g.bpm < b0 - 40, "holding the BPM - touch button repeats and lowers BPM fast");
            check(g.bpm >= BPM_MIN, "held touch BPM - never goes under minimum");
        }
        set_bpm_via_hold(&g, 120);

        {
            int w0 = g.wave;
            tap(&g, BTN_WAVE_X + BTN_WAVE_W / 2, CTRL_Y2 + CTRL_H / 2);
            check(g.wave == ((w0 + 1) & 3), "touch WAVE cycles the duty cycle");
            check(strstr(g.toast, "WAVE ") != NULL, "WAVE change shows a toast");
            tap(&g, BTN_WAVE_X + BTN_WAVE_W / 2, CTRL_Y2 + CTRL_H / 2);
            tap(&g, BTN_WAVE_X + BTN_WAVE_W / 2, CTRL_Y2 + CTRL_H / 2);
            tap(&g, BTN_WAVE_X + BTN_WAVE_W / 2, CTRL_Y2 + CTRL_H / 2);
            check(g.wave == w0, "4 WAVE taps wrap back to the first duty");
        }
        {
            int stp = 2; /* even step 3 has LEAD note 3 (G4) in MINT A */
            int n0 = CELL_NOTE(g.cells[0][TRACK_LEAD][stp]);
            g.cur_track = TRACK_KICK;
            g.cur_step = stp;
            tap(&g, BTN_NOTE_X + BTN_NOTE_W / 2, CTRL_Y2 + CTRL_H / 2);
            check(g.cur_track == TRACK_LEAD, "NOTE button jumps the cursor to the LEAD row");
            check(CELL_NOTE(g.cells[0][TRACK_LEAD][stp]) == ((n0 + 1) & 7),
                  "NOTE button cycles the selected LEAD step's note");
        }
        {
            int s0 = g.sound_on;
            tap(&g, BTN_SOUND_X + BTN_SOUND_W / 2, CTRL_Y2 + CTRL_H / 2);
            check(g.sound_on == !s0 && strcmp(g.toast, "MUTED") == 0, "SOUND button mutes and says MUTED");
            tap(&g, BTN_SOUND_X + BTN_SOUND_W / 2, CTRL_Y2 + CTRL_H / 2);
            check(g.sound_on == s0 && strcmp(g.toast, "SOUND ON") == 0, "SOUND button unmutes");
        }
        {
            int pat0 = g.cur_pattern;
            int bcount = count_all_on(&g, pat0);
            int other = count_all_on(&g, (pat0 + 1) % NUM_PATTERNS);
            check(bcount > 0, "current pattern has notes before CLEAR");
            tap(&g, BTN_CLEAR_X + BTN_CLEAR_W / 2, CTRL_Y1 + CTRL_H / 2);
            check(count_all_on(&g, pat0) == 0 && strcmp(g.toast, "CLEARED") == 0,
                  "CLEAR empties only the current pattern");
            check(count_all_on(&g, (pat0 + 1) % NUM_PATTERNS) == other,
                  "CLEAR leaves other patterns untouched");
        }

        /* SAVE / LOAD with and without SD */
        game_init(&g);
        game_set_save_available(&g, 0);
        check(g.save_available == 0, "save availability reports NO SD");
        tap(&g, BTN_SAVE_X + BTN_SAVE_W / 2, CTRL_Y1 + CTRL_H / 2);
        check(g.save_request == 0 && strcmp(g.toast, "NO SD CARD") == 0,
              "SAVE without SD shows NO SD CARD and does not request a write");
        tap(&g, BTN_LOAD_X + BTN_LOAD_W / 2, CTRL_Y1 + CTRL_H / 2);
        check(g.load_request == 0 && strcmp(g.toast, "NO SD CARD") == 0,
              "LOAD without SD shows NO SD CARD");

        game_set_save_available(&g, 1);
        tap(&g, BTN_SAVE_X + BTN_SAVE_W / 2, CTRL_Y1 + CTRL_H / 2);
        check(g.save_request == 1 && g.save_manual == 1, "SAVE with SD requests an immediate manual save");
        game_save_done(&g, 1, 1);
        check(g.save_request == 0 && g.save_manual == 0 && g.save_dirty == 0 &&
              strcmp(g.toast, "SAVED!") == 0 && has_trig(&g, TRIG_SFX, SFX_SAVE),
              "save completion clears dirty state and shows SAVED!");
        game_save_done(&g, 0, 1);
        check(strcmp(g.toast, "SAVE FAILED") == 0, "failed save shows SAVE FAILED");

        tap(&g, BTN_LOAD_X + BTN_LOAD_W / 2, CTRL_Y1 + CTRL_H / 2);
        check(g.load_request == 1, "LOAD with SD requests a load");
        game_load_done(&g, 0);
        check(g.load_request == 0 && strcmp(g.toast, "NO SAVE") == 0,
              "failed load shows NO SAVE and clears the request");

        /* locked 420 button */
        game_init(&g);
        tap(&g, BTN_420_X + BTN_420_W / 2, CTRL_Y2 + CTRL_H / 2);
        check(g.turbo == 0 && g.turbo_unlocked == 0 && strcmp(g.toast, "LOCKED? TRY BPM 42") == 0,
              "locked 420 button teases LOCKED? TRY BPM 42");
    }

    /* ---------------- 10. save export / import / corruption ---------------- */
    {
        unsigned char buf[SAVE_FILE_SIZE + 8];
        unsigned char good[SAVE_FILE_SIZE];
        Game h;
        int n;

        game_init(&g);
        game_set_save_available(&g, 1);
        /* alter a bunch of fields through real UI actions */
        set_bpm_via_hold(&g, 137);
        key(&g, GK_RIGHT); key(&g, GK_RIGHT);
        key(&g, GK_DOWN); key(&g, GK_DOWN); key(&g, GK_DOWN);
        key(&g, GK_B);                       /* LEAD note edit */
        key(&g, GK_R);
        tap(&g, cell_cx(3), cell_cy(0));     /* toggle KICK step 4 in pattern B */
        tap(&g, BTN_WAVE_X + 20, CTRL_Y2 + 10);      /* wave 1 -> 2 */
        tap(&g, BTN_WAVE_X + 20, CTRL_Y2 + 10);      /* wave 2 -> 3 */
        tap(&g, BTN_PAT_X0 + 2 * BTN_PAT_STRIDE + 10, BTN_PAT_Y + 10); /* pattern C */
        tap(&g, BTN_SOUND_X + 20, CTRL_Y2 + 10);     /* sound off */
        /* unlock 420 via X+Y combo, then leave turbo */
        step(&g, GK_X | GK_Y, GK_X | GK_Y, 0, 0, 0, 0);
        idle(&g, 2);
        step(&g, GK_X | GK_Y, GK_X | GK_Y, 0, 0, 0, 0);
        idle(&g, 2);
        check(g.turbo_unlocked == 1 && g.turbo == 0 && g.sound_on == 0 &&
              g.cur_pattern == 2 && g.wave == 3 && g.bpm == 137,
              "rich state prepared for save roundtrip");

        n = game_export_save(&g, buf, (int)sizeof(buf));
        check(n == SAVE_FILE_SIZE && n == 282, "export produces the fixed 282-byte TRBT v1 save");
        check(buf[0] == 'T' && buf[1] == 'R' && buf[2] == 'B' && buf[3] == 'T', "save begins with TRBT magic");
        check(buf[4] == 1 && buf[5] == 0 && buf[6] == (282 & 0xFF) && buf[7] == (282 >> 8),
              "save header carries version 1 and byte size 282");
        check(buf[8] == (game_crc32(buf + 12, SAVE_FILE_SIZE - 12) & 0xFF) &&
              buf[9] == ((game_crc32(buf + 12, SAVE_FILE_SIZE - 12) >> 8) & 0xFF) &&
              buf[10] == ((game_crc32(buf + 12, SAVE_FILE_SIZE - 12) >> 16) & 0xFF) &&
              buf[11] == ((game_crc32(buf + 12, SAVE_FILE_SIZE - 12) >> 24) & 0xFF),
              "CRC32 header matches bytes 12..281");
        /* cell payload order: pattern, track, step */
        {
            int p2, t2, s2, ok = 1;
            for (p2 = 0; p2 < NUM_PATTERNS; p2++)
                for (t2 = 0; t2 < NUM_TRACKS; t2++)
                    for (s2 = 0; s2 < NUM_STEPS; s2++)
                        if (buf[16 + p2 * 64 + t2 * 16 + s2] != g.cells[p2][t2][s2]) ok = 0;
            check(ok, "all 256 step cells are serialized in pattern/track/step order");
        }
        memcpy(good, buf, SAVE_FILE_SIZE);

        game_init(&h);
        game_set_save_available(&h, 1);
        check(game_import_save(&h, good, n) == 1, "valid save imports cleanly");
        check(h.save_loaded == 1 && h.save_dirty == 0 && h.save_request == 0 && h.playing == 0 &&
              strcmp(h.toast, "LOADED!") == 0, "import sets LOADED! toast, stops transport, clears dirty");
        check(has_trig(&h, TRIG_SFX, SFX_LOAD), "import queues the LOAD jingle");
        check(memcmp(h.cells, g.cells, sizeof g.cells) == 0, "all 4 patterns x 4 tracks x 16 steps round-trip");
        check(h.bpm == 137 && h.wave == 3 && h.cur_pattern == 2 && h.turbo_unlocked == 1 &&
              h.cur_track == g.cur_track && h.cur_step == g.cur_step && h.sound_on == 0 &&
              h.preset == g.preset && h.turbo == 0,
              "BPM, wave, pattern, 420 unlock, cursor, sound and preset round-trip");

        /* corruption / malformed files are all rejected without touching state */
        game_init(&h);
        memcpy(buf, good, SAVE_FILE_SIZE);
        buf[100] ^= 0x5A;
        check(game_import_save(&h, buf, n) == 0 && h.bpm == 120 && h.save_loaded == 0,
              "a single corrupted payload byte is rejected by CRC32");
        memcpy(buf, good, SAVE_FILE_SIZE);
        buf[SAVE_FILE_SIZE - 1] ^= 0x01;
        check(game_import_save(&h, buf, n) == 0, "a corrupted tail byte is rejected by CRC32");
        memcpy(buf, good, SAVE_FILE_SIZE);
        check(game_import_save(&h, buf, n - 1) == 0, "a truncated save is rejected");
        check(game_import_save(&h, buf, n + 1) == 0, "an over-long save is rejected");
        buf[0] = 'X';
        check(game_import_save(&h, buf, n) == 0, "a wrong magic is rejected");
        memcpy(buf, good, SAVE_FILE_SIZE);
        buf[4] = 2;
        check(game_import_save(&h, buf, n) == 0, "a future save version is safely ignored");
        memcpy(buf, good, SAVE_FILE_SIZE);
        buf[6] = 0x1B;
        check(game_import_save(&h, buf, n) == 0, "a wrong size header is rejected");

        /* crafted files with a valid CRC but invalid field values */
        memcpy(buf, good, SAVE_FILE_SIZE);
        buf[272] = 0xE7; buf[273] = 0x03; /* bpm = 999 */
        { uint32_t c = game_crc32(buf + 12, SAVE_FILE_SIZE - 12); buf[8] = (unsigned char)c; buf[9] = (unsigned char)(c >> 8); buf[10] = (unsigned char)(c >> 16); buf[11] = (unsigned char)(c >> 24); }
        check(game_import_save(&h, buf, n) == 0, "a valid CRC with out-of-range BPM (999) is rejected");

        memcpy(buf, good, SAVE_FILE_SIZE);
        buf[274] = 7; /* wave */
        { uint32_t c = game_crc32(buf + 12, SAVE_FILE_SIZE - 12); buf[8] = (unsigned char)c; buf[9] = (unsigned char)(c >> 8); buf[10] = (unsigned char)(c >> 16); buf[11] = (unsigned char)(c >> 24); }
        check(game_import_save(&h, buf, n) == 0, "a valid CRC with invalid wave (7) is rejected");

        memcpy(buf, good, SAVE_FILE_SIZE);
        buf[275] = 4; /* pattern */
        { uint32_t c = game_crc32(buf + 12, SAVE_FILE_SIZE - 12); buf[8] = (unsigned char)c; buf[9] = (unsigned char)(c >> 8); buf[10] = (unsigned char)(c >> 16); buf[11] = (unsigned char)(c >> 24); }
        check(game_import_save(&h, buf, n) == 0, "a valid CRC with invalid pattern (4) is rejected");

        memcpy(buf, good, SAVE_FILE_SIZE);
        buf[278] = 16; /* cur_step */
        { uint32_t c = game_crc32(buf + 12, SAVE_FILE_SIZE - 12); buf[8] = (unsigned char)c; buf[9] = (unsigned char)(c >> 8); buf[10] = (unsigned char)(c >> 16); buf[11] = (unsigned char)(c >> 24); }
        check(game_import_save(&h, buf, n) == 0, "a valid CRC with invalid cursor step (16) is rejected");

        memcpy(buf, good, SAVE_FILE_SIZE);
        buf[16] |= 0x20; /* reserved cell bits */
        { uint32_t c = game_crc32(buf + 12, SAVE_FILE_SIZE - 12); buf[8] = (unsigned char)c; buf[9] = (unsigned char)(c >> 8); buf[10] = (unsigned char)(c >> 16); buf[11] = (unsigned char)(c >> 24); }
        check(game_import_save(&h, buf, n) == 0, "a valid CRC with reserved cell bits set is rejected");

        memcpy(buf, good, SAVE_FILE_SIZE);
        check(game_export_save(&g, buf, SAVE_FILE_SIZE - 1) == 0, "export refuses a too-small buffer");

        /* after failed imports the game state is untouched */
        game_init(&h);
        memcpy(buf, good, SAVE_FILE_SIZE);
        buf[50] ^= 1;
        (void)game_import_save(&h, buf, n);
        check(h.bpm == 120 && h.cur_pattern == 0 && count_on(&h, 0, TRACK_KICK) == 4,
              "failed import leaves the live state untouched");
    }

    /* ---------------- 11. SONG MODE (v1.1.2): clean MIDI table + 3-voice player ---------------- */
    {
        const SongEvent *e0, *e1, *elast;
        int n = game_song_event_count();
        int total = game_song_total_frames();
        int max_midi = 0, min_midi = 127, sum_dur = 0, bad = 0, max_same = 0, run = 0;
        int i2, prev_frame = -1;

        check(n == 887, "Clean Melody v1.1.2 table holds 887 clean notes (2,030 raw -> 887)");
        check(n >= 500 && n <= 900 && n <= 2030,
              "clean note count is inside the 500..900 target and below the 2,030 raw notes");
        check(total == 9900 && total == 165 * 60,
              "SONG length is still 9,900 frames = 165.00 s = 02:45 (last note-off frame 9890 + 10 tail)");
        check(strcmp(game_song_title(), "JUMP DASH (CLEAN)") == 0,
              "SONG title is JUMP DASH (CLEAN)");
        check(game_song_event(-1) == NULL && game_song_event(n) == NULL,
              "song event accessor bounds are guarded");
        e0 = game_song_event(0);
        e1 = game_song_event(1);
        elast = game_song_event(n - 1);
        check(e0 && e0->frame == 11 && e0->midi == 77 && e0->dur == 18 && e0->vel == 73,
              "first clean note: frame 11 (tick 178 / 16), F5 (77), 18 frames, velocity 73");
        check(e1 && e1->frame == 41 && e1->midi == 65 && e1->dur == 15 && e1->vel == 57,
              "second clean note: frame 41, F4 (65), 15 frames, velocity 57 (weak frame-29 blip dropped)");
        check(elast && elast->frame == 9876 && elast->midi == 60 && elast->dur == 14 && elast->vel == 59,
              "last clean note: frame 9876, C4 (60), 14 frames, velocity 59");
        for (i2 = 0; i2 < n; i2++) {
            const SongEvent *e = game_song_event(i2);
            if (!e) { bad = 1; break; }
            if ((int)e->frame < prev_frame) bad = 1;
            if ((int)e->frame == prev_frame) run++; else run = 1;
            if (run > max_same) max_same = run;
            prev_frame = (int)e->frame;
            if (e->midi < min_midi) min_midi = e->midi;
            if (e->midi > max_midi) max_midi = e->midi;
            if (e->dur < 2) bad = 1;                  /* uint8: top is 255 by type */
            if (e->vel < 1 || e->vel > 127) bad = 1;
            if (e->vel < 52) bad = 1;                  /* quiet ghost notes filtered out */
            if ((int)e->frame + (int)e->dur > total) bad = 1;
            sum_dur += e->dur;
        }
        check(bad == 0, "every clean event is sorted by frame with dur>=2, vel 52..127 and ends before 9,900");
        check(min_midi == 31 && max_midi == 84, "pitch range is 31..84 (G1..C6) after cleaning (raw went on to D#6 87)");
        check(max_same == 3, "max clean note-ons sharing one 60 fps frame is 3 (clean 3-voice cap)");
        check(sum_dur == 11753, "total sounding time is 11,753 frames (avg 13.25 frames per note)");
        check(game_song_event(9)->frame == 162 && game_song_event(14)->frame == 188,
              "event indices line up: index 9 = frame 162, index 14 = frame 188");

        /* MIDI -> Hz */
        check(game_midi_freq(69) == 440 && game_midi_freq(81) == 880 && game_midi_freq(60) == 262 &&
              game_midi_freq(72) == 523 && game_midi_freq(87) == 1244,
              "MIDI 69=A4=440 Hz, 60=C4=262 Hz, 72=C5=523 Hz, 81=A5=880 Hz, 87=D#6=1244 Hz");
        check(game_midi_freq(31) == 64 && game_midi_freq(0) == 64 && game_midi_freq(35) == 64,
              "notes below the PSG floor are clamped to 64 Hz");
        check(game_midi_freq(127) == 8000 && game_midi_freq(120) == 8000,
              "very high notes are clamped to 8000 Hz");
        {
            int ok = 1, prevf = 0;
            for (i2 = 0; i2 < 128; i2++) {
                int f = game_midi_freq(i2);
                if (f < 64 || f > 8000 || f < prevf) ok = 0;
                prevf = f;
            }
            check(ok, "all 128 MIDI frequencies stay in 64..8000 Hz and never decrease");
        }
        {
            char nb[8];
            game_midi_name(60, nb); check(strcmp(nb, "C4") == 0, "game_midi_name(60) = C4");
            game_midi_name(31, nb); check(strcmp(nb, "G1") == 0, "game_midi_name(31) = G1");
            game_midi_name(87, nb); check(strcmp(nb, "D#6") == 0, "game_midi_name(87) = D#6");
            game_midi_name(69, nb); check(strcmp(nb, "A4") == 0, "game_midi_name(69) = A4");
        }
        check(game_song_group(31) == SONG_GROUP_BASS && game_song_group(51) == SONG_GROUP_BASS &&
              game_song_group(52) == SONG_GROUP_MID && game_song_group(71) == SONG_GROUP_MID &&
              game_song_group(72) == SONG_GROUP_LEAD && game_song_group(87) == SONG_GROUP_LEAD,
              "register groups: BASS < 52 <= MID < 72 <= LEAD");

        /* ---- entering SONG mode from the sequencer ---- */
        {
            uint8_t snap[NUM_PATTERNS][NUM_TRACKS][NUM_STEPS];
            uint8_t old_save[SAVE_FILE_SIZE], new_save[SAVE_FILE_SIZE];
            Game h;
            int pat0, tr0, st0, bpm0, wave0, preset0;

            game_init(&g);
            g.save_available = 1;
            check(g.song_mode == 0 && g.song_playing == 0 && g.song_loop == 1 && g.song_pos == 0,
                  "init: sequencer mode, SONG stopped, loop ON");
            key(&g, GK_START);            /* sequencer playing */
            idle(&g, 10);
            check(g.playing == 1, "sequencer running before SONG");
            memcpy(snap, g.cells, sizeof snap);
            pat0 = g.cur_pattern; tr0 = g.cur_track; st0 = g.cur_step;
            bpm0 = g.bpm; wave0 = g.wave; preset0 = g.preset;

            touch_down(&g, BTN_SONG_X + BTN_SONG_W / 2, BTN_SONG_Y + BTN_SONG_H / 2);
            check(g.song_mode == 1 && g.song_playing == 1 && g.song_pos == 0 && g.song_next_ev == 0 &&
                  g.song_voices == 0 && g.playing == 0 && g.step_pos == 0 && g.step_acc == 0,
                  "tapping SONG enters the full-MIDI player (sequencer silenced, song_pos 0)");
            check(strcmp(g.toast, "FULL SONG!!") == 0 && has_trig(&g, TRIG_SFX, SFX_PLAY),
                  "SONG entry shows FULL SONG!! toast + PLAY blip");
            check(strig_has(&g, STRIG_STOP, -1, -1), "SONG entry queues STRIG_STOP to silence old voices");
            touch_up(&g, BTN_SONG_X + BTN_SONG_W / 2, BTN_SONG_Y + BTN_SONG_H / 2);
            render_check(&g);

            /* progression up to the first note at frame 11 */
            while (g.song_pos < 10) step(&g, 0, 0, 0, 0, 0, 0);
            check(g.song_pos == 10 && g.song_notes_fired == 0 && g.song_voices == 0,
                  "frames 1..10: silent intro, no notes fired before frame 11");
            step(&g, 0, 0, 0, 0, 0, 0);         /* song_pos 11 -> first note */
            check(g.song_pos == 11 && g.song_notes_fired == 1 && g.song_voices == 1 &&
                  g.song_v[0].active && g.song_v[0].midi == 77 && g.song_v[0].vel == 73 &&
                  g.song_v[0].start_pos == 11 && g.song_v[0].end_pos == 29,
                  "frame 11 fires note 1 into slot 0: F5 vel 73 for 18 frames (ends at 29)");
            check(strig_has(&g, STRIG_ON, 0, 77), "frame 11 queues STRIG_ON slot 0 midi 77");
            check(g.song_eq[SONG_GROUP_LEAD] >= 10 && g.song_voice_env[0] == 16,
                  "LEAD EQ meter and voice pulse light up on the first note");
            check(game_song_voice_segs(&g, 0) == 7 && game_song_voice_segs(&g, 1) == 0 &&
                  game_song_voice_segs(&g, -1) == 0 && game_song_voice_segs(&g, 6) == 0,
                  "voice strip 0 shows 7/7 segments on trigger, idle/invalid slots show 0");
            idle(&g, 9);                        /* song_pos 20, 9 of 18 frames elapsed */
            check(g.song_pos == 20 && game_song_voice_segs(&g, 0) == 4,
                  "voice strip drains as the note sounds (frame 20 -> 4/7 segments)");
            while (g.song_pos < 128) step(&g, 0, 0, 0, 0, 0, 0);
            step(&g, 0, 0, 0, 0, 0, 0);         /* frame 129: clean LEAD note F5 */
            check(g.song_pos == 129 && g.song_voices == 1 && g.song_notes_fired == 6 &&
                  voice_has_midi(&g, 77),
                  "frame 129 fires 1 clean LEAD note (F5 77, vel 57) -> 1 voice (6 notes fired so far)");
            check(strig_count(&g, STRIG_ON) == 1, "frame 129 queues 1 STRIG_ON command for the PSG layer");
            while (g.song_pos < 135) step(&g, 0, 0, 0, 0, 0, 0);
            check(g.song_pos == 135 && g.song_voices == 2 && g.song_notes_fired == 7 &&
                  voice_has_midi(&g, 46) && voice_has_midi(&g, 77),
                  "frame 135 adds the BASS anchor A#2 (46): 2 clean voices (LEAD + BASS)");
            while (g.song_pos < 142) step(&g, 0, 0, 0, 0, 0, 0);
            check(g.song_pos == 142 && g.song_voices == 3 && g.song_notes_fired == 9 &&
                  voice_has_midi(&g, 46) && voice_has_midi(&g, 65) && voice_has_midi(&g, 69),
                  "frame 142 fires F4 (65) + A4 (69) at once -> 3 clean voices (BASS 46 + MID 65 + melody 69)");
            check(strig_count(&g, STRIG_ON) == 2, "frame 142 queues 2 STRIG_ON commands (the 3-voice cap holds)");
            check(game_song_voice_segs(&g, 3) == 0 && game_song_voice_segs(&g, 4) == 0 &&
                  game_song_voice_segs(&g, 5) == 0,
                  "voice strips V4..V6 stay idle: no muddy 6-voice chord anymore");
            while (g.song_pos < 351) step(&g, 0, 0, 0, 0, 0, 0);
            check(g.song_pos == 351 && g.song_voices == 3 &&
                  voice_has_midi(&g, 50) && voice_has_midi(&g, 69) && voice_has_midi(&g, 84),
                  "frame 351 sounds BASS D3 (50) + MID A4 (69) + LEAD C6 (84): all 3 clean voices");
            check(g.song_eq[SONG_GROUP_BASS] > 0 && g.song_eq[SONG_GROUP_MID] > 0 &&
                  g.song_eq[SONG_GROUP_LEAD] > 0,
                  "all three register meters (BASS / MID / LEAD) are lit by the live voices");

            /* ---- exit: patterns / sequencer state untouched ---- */
            key(&g, GK_A); key(&g, GK_B); key(&g, GK_R); key(&g, GK_SELECT);
            tap(&g, cell_cx(0), cell_cy(0));
            touch_down(&g, BTN_BPM_MINUS_X + 5, BTN_PLAY_Y + 10);
            touch_up(&g, BTN_BPM_MINUS_X + 5, BTN_PLAY_Y + 10);
            check(memcmp(g.cells, snap, sizeof snap) == 0 && g.cur_pattern == pat0 &&
                  g.bpm == bpm0 && g.preset == preset0,
                  "while the SONG page is up, grid keys, grid touches and BPM taps are ignored");
            tap(&g, SG_EXIT_X + SG_EXIT_W / 2, SG_TOP_Y + SG_TOP_H / 2);
            check(g.song_mode == 0 && g.song_playing == 0 && g.song_pos == 0 && g.song_voices == 0 &&
                  strcmp(g.toast, "SEQUENCER") == 0,
                  "EXIT button returns to the sequencer page (SEQUENCER toast, song stopped)");
            check(memcmp(g.cells, snap, sizeof snap) == 0 && g.cur_pattern == pat0 &&
                  g.bpm == bpm0 && g.wave == wave0 && g.preset == preset0 &&
                  g.cur_track == tr0 && g.cur_step == st0 && g.playing == 0,
                  "patterns, BPM, wave, preset and cursor are untouched after the SONG session");
            render_check(&g);
            key(&g, GK_START);
            check(g.playing == 1 && g.step_pos == 0 && has_trig(&g, TRIG_KICK, -1),
                  "sequencer plays normally again right after leaving SONG mode");
            key(&g, GK_START);

            /* L+R physical shortcut toggles SONG mode both ways */
            game_init(&g);
            key(&g, GK_L | GK_R);
            check(g.song_mode == 1 && g.song_playing == 1 && g.song_pos == 0,
                  "L+R together enters SONG mode (keyboard shortcut)");
            idle(&g, 5);
            key(&g, GK_L | GK_R);
            check(g.song_mode == 0 && g.song_playing == 0 && g.song_voices == 0 &&
                  strig_has(&g, STRIG_STOP, -1, -1),
                  "L+R again leaves SONG mode and queues STRIG_STOP");

            /* v1 save layout is byte-identical for the same sequencer state */
            game_init(&h);
            check(game_export_save(&h, old_save, SAVE_FILE_SIZE) == SAVE_FILE_SIZE,
                  "v1 save export still returns 282 bytes");
            game_init(&g);
            key(&g, GK_L | GK_R);
            idle(&g, 200);
            key(&g, GK_L | GK_R);
            check(game_export_save(&g, new_save, SAVE_FILE_SIZE) == SAVE_FILE_SIZE &&
                  memcmp(old_save, new_save, SAVE_FILE_SIZE) == 0,
                  "a SONG session leaves the 282-byte TRBT v1 save byte-identical (no new fields)");
            /* an existing v1 save still imports, even from inside SONG mode */
            game_init(&g);
            key(&g, GK_L | GK_R);
            idle(&g, 100);
            check(game_import_save(&g, old_save, SAVE_FILE_SIZE) == 1 && g.song_mode == 0 &&
                  g.song_playing == 0 && g.song_voices == 0 && g.playing == 0 &&
                  strcmp(g.toast, "LOADED!") == 0,
                  "loading a v1 save during SONG mode exits SONG mode and loads cleanly");
        }

        /* ---- full song pass with loop OFF: 887 fired, 0 dropped, max 3 voices ---- */
        {
            int f, on_cnt = 0, stop_cnt = 0, max_voices = 0, bad_slot = 0, bad_range = 0;
            int ended_at = -1, saw142 = 0, saw351 = 0, eq_all3 = 0, bad_pos = 0;

            game_init(&g);
            g.save_available = 1;
            touch_down(&g, BTN_SONG_X + BTN_SONG_W / 2, BTN_SONG_Y + BTN_SONG_H / 2);
            touch_up(&g, BTN_SONG_X + BTN_SONG_W / 2, BTN_SONG_Y + BTN_SONG_H / 2);
            tap(&g, SG_LOOP_X + SG_LOOP_W / 2, SG_TOP_Y + SG_TOP_H / 2);
            check(g.song_loop == 0 && strcmp(g.toast, "LOOP OFF") == 0,
                  "LOOP button toggles looping off (LOOP OFF toast)");
            touch_down(&g, SG_RESTART_X + SG_RESTART_W / 2, SG_TOP_Y + SG_TOP_H / 2);
            check(g.song_pos == 0 && g.song_next_ev == 0 && g.song_playing == 1 &&
                  strcmp(g.toast, "RESTART") == 0,
                  "RESTART from paused/stopped runs from frame 0");
            touch_up(&g, SG_RESTART_X + SG_RESTART_W / 2, SG_TOP_Y + SG_TOP_H / 2);
            check(g.song_pos == 1, "one frame after RESTART the song is at frame 1");

            for (f = 0; f < 9940; f++) {
                step(&g, 0, 0, 0, 0, 0, 0);
                for (i2 = 0; i2 < g.strig_n; i2++) {
                    const SongTrigger *tr = &g.strig[i2];
                    if (tr->kind == STRIG_ON) {
                        on_cnt++;
                        if (tr->slot >= SONG_VOICES) bad_slot = 1;
                        if (tr->midi < 31 || tr->midi > 84 || tr->dur < 2) bad_range = 1;
                    } else if (tr->kind == STRIG_STOP) stop_cnt++;
                }
                if (g.song_voices > max_voices) max_voices = g.song_voices;
                if (g.song_pos == 142 && g.song_voices == 3 && g.song_notes_fired == 9) saw142 = 1;
                if (g.song_pos == 351 && g.song_voices == 3 &&
                    voice_has_midi(&g, 50) && voice_has_midi(&g, 69) && voice_has_midi(&g, 84)) saw351 = 1;
                if (g.song_eq[0] > 0 && g.song_eq[1] > 0 && g.song_eq[2] > 0) eq_all3 = 1;
                if (g.song_playing && (g.song_pos < 0 || g.song_pos >= total)) bad_pos = 1;
                if (g.song_playing == 0 && ended_at < 0) ended_at = f;
            }
            printf("  SONG full pass: on=%d stop=%d max_voices=%d fired=%d dropped=%d ended_at=%d\n",
                   on_cnt, stop_cnt, max_voices, g.song_notes_fired, g.song_notes_dropped, ended_at);
            check(saw142, "full pass: frame 142 reaches 3 clean voices with 9 notes fired");
            check(saw351, "full pass: frame 351 sounds BASS 50 + MID 69 + LEAD 84 (all 3 meters lit)");
            check(eq_all3, "full pass: BASS, MID and LEAD meters are all lit at some point");
            check(bad_slot == 0 && bad_range == 0, "full pass: every STRIG_ON has slot 0..5, midi 31..84, dur 2..255");
            check(max_voices == 3 && bad_pos == 0, "full pass: at most 3 voices sound at once (clean melody cap) and song_pos stays inside 0..9899");
            check(g.song_playing == 0 && g.song_pos == total && ended_at > 9800 &&
                  g.song_next_ev == n && g.song_voices == 0 && stop_cnt >= 1,
                  "loop OFF: song stops exactly at frame 9,900 with all events consumed and a STRIG_STOP queued");
            check(strcmp(g.toast, "SONG END") == 0,
                  "loop OFF end shows the SONG END toast");
            {
                int any = 0;
                for (i2 = 0; i2 < SONG_VOICES; i2++) if (g.song_v[i2].active) any = 1;
                check(any == 0 && g.song_eq[0] == 0 && g.song_eq[1] == 0 && g.song_eq[2] == 0,
                      "clean stop: every voice slot and EQ meter is cleared");
            }
            check(g.song_notes_fired == 887 && g.song_notes_dropped == 0 &&
                  g.song_notes_fired + g.song_notes_dropped == n && on_cnt == 887,
                  "all 887 clean notes are accounted for: 887 fired on the 3 clean voices + 0 dropped");
            touch_down(&g, BTN_PLAY_X + BTN_PLAY_W / 2, BTN_PLAY_Y + BTN_PLAY_H / 2);
            check(g.song_playing == 1 && g.song_pos == 0 && g.song_next_ev == 0 &&
                  strcmp(g.toast, "PLAY") == 0,
                  "PLAY after SONG END restarts from frame 0");
            touch_up(&g, BTN_PLAY_X + BTN_PLAY_W / 2, BTN_PLAY_Y + BTN_PLAY_H / 2);
        }

        /* ---- loop ON: wrap at the end and keep playing ---- */
        {
            int exp;
            game_init(&g);
            g.save_available = 1;
            key(&g, GK_L | GK_R);
            touch_down(&g, SG_BAR_X + SG_BAR_W - 2, SG_BAR_Y + SG_BAR_H / 2);
            exp = ((SG_BAR_W - 2) * total) / SG_BAR_W;
            check(g.song_pos == exp && g.song_next_ev == song_lower_bound(exp),
                  "timeline tap seeks: frame = (tx - SG_BAR_X) * total / SG_BAR_W, next_ev = lower_bound");
            check(strcmp(g.toast, "SEEK") == 0 && strig_has(&g, STRIG_STOP, -1, -1),
                  "seek shows the SEEK toast and clears sounding voices (STRIG_STOP)");
            touch_up(&g, SG_BAR_X + SG_BAR_W - 2, SG_BAR_Y + SG_BAR_H / 2);
            {
                int f, saw_stop = 0, wrapped = 0, prev_pos = g.song_pos;
                for (f = 0; f < 120; f++) {
                    step(&g, 0, 0, 0, 0, 0, 0);
                    if (strig_has(&g, STRIG_STOP, -1, -1)) saw_stop = 1;
                    if (g.song_pos < prev_pos) wrapped = 1;
                    prev_pos = g.song_pos;
                }
                check(wrapped && saw_stop && g.song_playing == 1 && g.song_pos < 60 &&
                      g.song_pos == 37 && g.song_next_ev == 1 && g.song_voices == 0,
                      "loop ON: wraps from 9,899 to 0, queues STRIG_STOP and keeps playing (frame 37 is the clean breath after F5)");
                check(g.song_pos == (exp + 1 + 120) - total,
                      "wrap position is exact: (seek + frames elapsed) mod 9,900");
                idle(&g, 4);
                check(g.song_pos == 41 && g.song_voices == 1 && voice_has_midi(&g, 65) &&
                      g.song_next_ev == 2,
                      "loop ON: after the wrap the cleaned melody restarts cleanly at frame 41 (F4 65 fires again)");
            }
        }

        /* ---- pause / resume / RESTART ---- */
        {
            game_init(&g);
            g.save_available = 1;
            key(&g, GK_L | GK_R);
            idle(&g, 20);
            check(g.song_pos == 20 && g.song_playing == 1 && g.song_voices == 1,
                  "song plays frame by frame: 20 frames -> song_pos 20 with 1 sounding voice (F5, frames 11..28)");
            key(&g, GK_START);
            check(g.song_playing == 0 && g.song_pos == 21 && g.song_voices == 0 &&
                  strcmp(g.toast, "STOP") == 0 && strig_has(&g, STRIG_STOP, -1, -1),
                  "START in SONG mode stops (STOP toast): voices cleared, STRIG_STOP queued, pos kept at 21");
            {
                int any = 0;
                for (i2 = 0; i2 < SONG_VOICES; i2++) if (g.song_v[i2].active) any = 1;
                check(any == 0 && g.song_eq[0] == 0 && g.song_eq[1] == 0 && g.song_eq[2] == 0,
                      "clean stop: every voice slot and EQ meter is zeroed");
            }
            key(&g, GK_START);
            check(g.song_playing == 1 && g.song_pos == 21 && strcmp(g.toast, "PLAY") == 0,
                  "START again resumes from frame 21");
            idle(&g, 5);
            check(g.song_pos == 26, "resumed song advances frame-accurately (21 -> 26)");
            touch_down(&g, SG_RESTART_X + SG_RESTART_W / 2, SG_TOP_Y + SG_TOP_H / 2);
            check(g.song_pos == 0 && g.song_next_ev == 0 && g.song_playing == 1 &&
                  strcmp(g.toast, "RESTART") == 0 && strig_has(&g, STRIG_STOP, -1, -1),
                  "RESTART button jumps back to frame 0 and keeps playing");
            touch_up(&g, SG_RESTART_X + SG_RESTART_W / 2, SG_TOP_Y + SG_TOP_H / 2);
        }

        /* ---- SONG page toolbar: SOUND + EXIT hit boxes ---- */
        {
            game_init(&g);
            key(&g, GK_L | GK_R);
            tap(&g, SG_SOUND_X + SG_SOUND_W / 2, SG_TOP_Y + SG_TOP_H / 2);
            check(g.sound_on == 0 && strcmp(g.toast, "MUTED") == 0 && g.song_mode == 1,
                  "SONG page SOUND button mutes without leaving the song page");
            tap(&g, SG_SOUND_X + SG_SOUND_W / 2, SG_TOP_Y + SG_TOP_H / 2);
            check(g.sound_on == 1 && strcmp(g.toast, "SOUND ON") == 0, "SONG page SOUND button unmutes");
            tap(&g, BTN_PLAY_X + BTN_PLAY_W / 2, BTN_PLAY_Y + BTN_PLAY_H / 2);
            check(g.song_playing == 0 && strcmp(g.toast, "STOP") == 0, "SONG page PLAY/STOP pauses the song");
            tap(&g, BTN_PLAY_X + BTN_PLAY_W / 2, BTN_PLAY_Y + BTN_PLAY_H / 2);
            check(g.song_playing == 1 && strcmp(g.toast, "PLAY") == 0, "SONG page PLAY resumes the song");
            render_check(&g);
        }
    }

    /* ---------------- 12. render sanity on both screens ---------------- */
    game_init(&g);
    render_check(&g);
    printf("check ok: initial render is opaque and colourful on both screens\n");
    key(&g, GK_START);
    idle(&g, 40);
    render_check(&g);
    printf("check ok: playing render is opaque and colourful on both screens\n");
    step(&g, GK_X | GK_Y, GK_X | GK_Y, 0, 0, 0, 0);
    idle(&g, 10);
    render_check(&g);
    printf("check ok: 420 TURBO gold render is opaque and colourful on both screens\n");

    /* v1.1.2 SONG page render: stopped, playing with 3 clean voices, and in gold turbo */
    game_init(&g);
    key(&g, GK_L | GK_R);
    render_check(&g);
    {
        int guard = 0;
        while (g.song_pos < 142 && guard++ < 400) step(&g, 0, 0, 0, 0, 0, 0);
    }
    render_check(&g);
    printf("check ok: SONG page render (3 active clean voices) is opaque and colourful on both screens\n");
    key(&g, GK_START);
    render_check(&g);
    printf("check ok: SONG page paused render is opaque and colourful on both screens\n");
    game_init(&g);
    step(&g, GK_X | GK_Y, GK_X | GK_Y, 0, 0, 0, 0);   /* unlock gold turbo */
    key(&g, GK_L | GK_R);
    idle(&g, 30);
    render_check(&g);
    printf("check ok: SONG page gold TURBO render is opaque and colourful on both screens\n");

    printf("ALL CHECKS PASSED\n");
}

/* ============================================================ fuzz */

static void run_fuzz(long frames, unsigned seed)
{
    Game g;
    uint32_t s = seed;
    long f;
    int renders = 0;

    game_init(&g);
    g.save_available = 1;

    for (f = 0; f < frames; f++) {
        uint16_t down = 0, held = 0;
        int r, touch, tdown, tx, ty;

        s = s * 1103515245u + 12345u;
        r = (int)((s >> 16) & 1023u);
        if (r < 4) down = GK_A;
        else if (r < 8) down = GK_B;
        else if (r < 12) down = GK_START;
        else if (r < 16) down = GK_SELECT;
        else if (r < 22) down = GK_L;
        else if (r < 28) down = GK_R;
        else if (r < 50) down = GK_LEFT;
        else if (r < 72) down = GK_RIGHT;
        else if (r < 84) down = GK_UP;
        else if (r < 96) down = GK_DOWN;
        else if (r < 120) down = GK_X;
        else if (r < 144) down = GK_Y;
        else if (r < 146) down = GK_X | GK_Y;

        /* random *held* state, independent of down, to exercise repeat logic */
        if ((s >> 10) & 7u) {
            static const uint16_t mods[6] = { GK_X, GK_Y, GK_X | GK_Y, GK_LEFT, GK_A, GK_START };
            held = mods[(s >> 13) % 6u] | down;
        } else {
            held = down;
        }

        touch = ((s >> 7) & 3u) == 0 ? 1 : 0;
        tdown = (touch && ((s >> 9) & 3u) == 0) ? 1 : 0;
        tx = (int)((s >> 12) % 256u);
        ty = (int)((s >> 20) % 192u);

        /* keep the touch flag consistent with down state (touch down only when touching) */
        if (tdown) touch = 1;
        step(&g, down, held, touch, tdown, tx, ty);

        /* save/load request emulation like the platform layer */
        if (g.load_request) game_load_done(&g, (int)((s >> 4) & 1u));
        if (g.save_request) game_save_done(&g, 1, g.save_manual);

        if (g.bpm < BPM_MIN || g.bpm > BPM_MAX || g.turbo < 0 || g.turbo > 1 ||
            g.turbo_unlocked < 0 || g.turbo_unlocked > 1 ||
            (game_effective_bpm(&g) != g.bpm && game_effective_bpm(&g) != BPM_TURBO)) {
            printf("INVARIANT FAIL (tempo) at frame %ld bpm=%d turbo=%d\n", f, g.bpm, g.turbo);
            exit(2);
        }
        if (g.cur_pattern < 0 || g.cur_pattern >= NUM_PATTERNS ||
            g.cur_track < 0 || g.cur_track >= NUM_TRACKS ||
            g.cur_step < 0 || g.cur_step >= NUM_STEPS ||
            g.wave < 0 || g.wave >= 4 || g.preset < 0 || g.preset >= NUM_PRESETS ||
            g.step_pos < 0 || g.step_pos >= NUM_STEPS ||
            g.step_acc < 0 || g.step_acc >= STEP_UNITS ||
            g.trig_n < 0 || g.trig_n > MAX_TRIG || g.toast_t < 0) {
            printf("INVARIANT FAIL (state) at frame %ld pat=%d trk=%d stp=%d wave=%d preset=%d pos=%d acc=%d trig=%d\n",
                   f, g.cur_pattern, g.cur_track, g.cur_step, g.wave, g.preset,
                   g.step_pos, g.step_acc, g.trig_n);
            exit(2);
        }
        {
            int p2, t2, s2;
            for (p2 = 0; p2 < NUM_PATTERNS; p2++)
                for (t2 = 0; t2 < NUM_TRACKS; t2++)
                    for (s2 = 0; s2 < NUM_STEPS; s2++)
                        if (g.cells[p2][t2][s2] & 0xE0) {
                            printf("INVARIANT FAIL (cell bits) at frame %ld\n", f);
                            exit(2);
                        }
        }
        /* v1.1 SONG mode invariants */
        if (g.song_mode < 0 || g.song_mode > 1 || g.song_playing < 0 || g.song_playing > 1 ||
            g.song_loop < 0 || g.song_loop > 1 ||
            g.song_pos < 0 || g.song_pos > game_song_total_frames() ||
            g.song_next_ev < 0 || g.song_next_ev > game_song_event_count() ||
            g.song_voices < 0 || g.song_voices > SONG_VOICES ||
            g.strig_n < 0 || g.strig_n > MAX_SONG_TRIG ||
            g.song_notes_fired < 0 || g.song_notes_dropped < 0 ||
            g.song_eq[0] < 0 || g.song_eq[0] > 16 || g.song_eq[1] < 0 || g.song_eq[1] > 16 ||
            g.song_eq[2] < 0 || g.song_eq[2] > 16) {
            printf("INVARIANT FAIL (song) at frame %ld mode=%d playing=%d pos=%d next=%d voices=%d strig=%d\n",
                   f, g.song_mode, g.song_playing, g.song_pos, g.song_next_ev, g.song_voices, g.strig_n);
            exit(2);
        }
        if (!g.song_mode && (g.song_playing || g.song_voices)) {
            printf("INVARIANT FAIL (song outside mode) at frame %ld\n", f);
            exit(2);
        }
        {
            int v2, active2 = 0;
            for (v2 = 0; v2 < SONG_VOICES; v2++) {
                if (g.song_v[v2].active) {
                    active2++;
                    if (g.song_v[v2].midi < 1 || g.song_v[v2].midi > 127) {
                        printf("INVARIANT FAIL (song voice midi) at frame %ld\n", f);
                        exit(2);
                    }
                    if (g.song_v[v2].end_pos <= g.song_pos && g.song_playing) {
                        /* voices are released at end_pos before new notes fire */
                        printf("INVARIANT FAIL (stale voice) at frame %ld\n", f);
                        exit(2);
                    }
                }
                if (g.song_voice_env[v2] < 0 || g.song_voice_env[v2] > 16) {
                    printf("INVARIANT FAIL (song env) at frame %ld\n", f);
                    exit(2);
                }
            }
            if (active2 != g.song_voices) {
                printf("INVARIANT FAIL (voice count %d vs %d) at frame %ld\n", active2, g.song_voices, f);
                exit(2);
            }
            for (v2 = 0; v2 < g.strig_n; v2++) {
                const SongTrigger *tr = &g.strig[v2];
                if (tr->kind == STRIG_ON && (tr->slot >= SONG_VOICES || tr->midi > 127 || tr->dur < 1)) {
                    printf("INVARIANT FAIL (song trig) at frame %ld\n", f);
                    exit(2);
                }
            }
        }
        if ((f % 53) == 0) {
            render_check(&g);
            renders++;
        }
    }
    printf("fuzz ok: %ld frames, %d full renders verified, final bpm=%d turbo=%d pattern=%d\n",
           frames, renders, g.bpm, g.turbo, g.cur_pattern);
}

/* ------------------------------------------------------------------ main */

int main(int argc, char **argv)
{
    if (argc >= 2 && strcmp(argv[1], "checks") == 0) {
        run_checks();
        return 0;
    }
    if (argc >= 2 && strcmp(argv[1], "shots") == 0) {
        if (argc >= 3) g_outdir = argv[2];
        run_shots();
        return 0;
    }
    if (argc >= 2 && strcmp(argv[1], "fuzz") == 0) {
        long frames = argc >= 3 ? atol(argv[2]) : 30000;
        run_fuzz(frames, 0xDEADBEEFu);
        return 0;
    }
    fprintf(stderr, "usage: %s checks | shots [dir] | fuzz [frames]\n", argv[0]);
    return 1;
}
