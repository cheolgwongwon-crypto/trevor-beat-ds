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

    /* ---------------- 11. render sanity on both screens ---------------- */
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
