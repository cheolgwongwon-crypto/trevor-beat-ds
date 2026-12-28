#!/usr/bin/env python3
"""midi2c.py - Standard MIDI File -> TREVOR BEAT DS v1.1.2 SONG mode C header.

Pure Python standard library (no mido / numpy needed).

    python3 tools/midi2c.py <input.mid> source/song_jump_dash.h
    python3 tools/midi2c.py --raw <input.mid> source/song_jump_dash.h

What it does
------------
* Parses SMF format 0 or 1 (running status, meta events, tempo map).
* Pairs every note-on with its note-off FIFO per (channel, pitch) so
  overlapping same-pitch Basic Pitch notes are kept (2,030 notes in our file).
* Converts every note to Nintendo DS 60 fps frame units:
      seconds = sum over tempo segments (ticks / ppq * tempo_us / 1e6)
      frame   = floor(seconds * 60 + 0.5)
  For the Basic Pitch file (ppq 480, no tempo event -> 120 BPM) that is the
  exact integer relation frame = round(tick / 16): 1 tick = 1.0417 ms.
* Keeps every note as one SongEvent {uint16 frame; uint8 midi, dur, vel;}
      dur = max(2, round((end - start) * 60)) frames, capped at 255
        (notes shorter than one 60 fps frame are lifted to a 2-frame blip so
         they stay audible on the PSG; the longest note here is 100 frames).
* v1.1.2 "Clean Melody Edition" (default): the raw Basic Pitch transcription
  is a dense MP3 mix, so 2,030 notes include quiet ghost notes, short
  overtone chirps and inner-chord clutter that bury the melody on the DS
  PSG.  clean_notes() filters those out and arranges what is left as at most
  3 clean simultaneous voices (1 LEAD melody + 1 BASS anchor + 0..1 loud MID
  harmony).  --raw skips this stage and emits the untouched transcription.
* Builds a 64-bin "energy overview" (average simultaneous voices per bin,
  scaled to 0..15) for the timeline graph in the UI.
* The runtime (source/game.c) still has 6 PSG tone voice slots; because the
  cleaned table never has more than 3 notes sounding at once, the 6-voice
  selection always finds a free slot and no note is ever dropped.
"""
import hashlib
import os
import struct
import sys

FRAMES_PER_SECOND = 60
MIN_DUR_FRAMES = 2
MAX_DUR_FRAMES = 255
ENERGY_BINS = 64

# ------------------------------------------------- v1.1.2 clean-melody mix
# Raw Basic Pitch output (2,030 notes) comes from a dense 8-bit hyperpop MP3
# mix.  On the DS PSG the extra voices just smear the tune, so v1.1.2 keeps
# only the bright top-line melody, one bass anchor and (when loud) one
# harmony note.  Thresholds were chosen from the raw histograms:
#   velocity 22..97 (median ~55)   -> drop vel < 52 (quiet ghost/bleed notes)
#   duration 7..100 frames         -> drop dur < 12 frames unless vel >= 68
#   octave/double-octave twins within 2 frames -> drop the quieter one
#                                     when it is >= 8 vel weaker (overtone)
#   voice roles: LEAD = highest note >= 55 (G3)
#                BASS = lowest note <= 51 (D#3)
#                MID  = one leftover harmony note, only when vel >= 65
#                       (and below the C5 / midi 72 lead register)
CLEAN_VEL_MIN = 52
CLEAN_BLIP_DUR = 12
CLEAN_BLIP_VEL = 68
CLEAN_OCTAVE_WINDOW = 2
CLEAN_OCTAVE_DIFF = 8
CLEAN_LEAD_MIN = 55
CLEAN_BASS_MAX = 51
CLEAN_MID_VEL = 65
CLEAN_MID_MAX = 71
CLEAN_POLYPHONY = 3
CLEAN_ENERGY_SCALE = 5.0   # 3 voices -> 15 (instead of 3.5 for the 6-voice raw table)

NOTE_NAMES = ["C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"]


def note_name(midi):
    return "%s%d" % (NOTE_NAMES[midi % 12], midi // 12 - 1)


# ----------------------------------------------------------------- SMF parser

def read_varlen(data, pos):
    value = 0
    while True:
        b = data[pos]
        pos += 1
        value = (value << 7) | (b & 0x7F)
        if not (b & 0x80):
            break
    return value, pos


def parse_smf(data):
    """Return (format, division, notes, tempos, info)."""
    if data[:4] != b"MThd":
        raise ValueError("not a Standard MIDI File (missing MThd)")
    hlen = struct.unpack(">I", data[4:8])[0]
    fmt, ntrks, division = struct.unpack(">HHH", data[8:14])
    if division & 0x8000:
        raise ValueError("SMPTE time division is not supported")
    pos = 8 + hlen

    notes = []   # (start_tick, end_tick, midi, vel, channel)
    tempos = []  # (tick, us_per_quarter)
    info = {"tracks": 0, "note_on": 0, "note_off": 0, "meta": 0, "unmatched": 0}

    for _ in range(ntrks):
        if data[pos:pos + 4] != b"MTrk":
            raise ValueError("missing MTrk header at byte %d" % pos)
        tlen = struct.unpack(">I", data[pos + 4:pos + 8])[0]
        body = data[pos + 8:pos + 8 + tlen]
        pos += 8 + tlen
        info["tracks"] += 1

        p = 0
        tick = 0
        running = None
        open_q = {}  # (channel, pitch) -> list of [start_tick, vel] FIFO
        while p < len(body):
            delta, p = read_varlen(body, p)
            tick += delta
            status = body[p]
            if status & 0x80:
                p += 1
                if status < 0xF0:
                    running = status
            else:
                status = running
                if status is None:
                    raise ValueError("running status without previous status")

            if status == 0xFF:  # meta
                mtype = body[p]
                p += 1
                mlen, p = read_varlen(body, p)
                mdata = body[p:p + mlen]
                p += mlen
                info["meta"] += 1
                if mtype == 0x51 and mlen == 3:
                    tempos.append((tick, (mdata[0] << 16) | (mdata[1] << 8) | mdata[2]))
                continue
            if status in (0xF0, 0xF7):  # sysex
                slen, p = read_varlen(body, p)
                p += slen
                continue

            kind = status & 0xF0
            ch = status & 0x0F
            if kind in (0xC0, 0xD0):  # program change / channel pressure
                p += 1
                continue
            d1 = body[p]
            d2 = body[p + 1]
            p += 2
            if kind == 0x90 and d2 > 0:
                info["note_on"] += 1
                open_q.setdefault((ch, d1), []).append((tick, d2))
            elif kind == 0x80 or (kind == 0x90 and d2 == 0):
                info["note_off"] += 1
                q = open_q.get((ch, d1))
                if q:
                    st, vel = q.pop(0)
                    if tick > st:
                        notes.append((st, tick, d1, vel, ch))
                    else:
                        # zero-length note: nudge to 1 tick so it stays a blip
                        notes.append((st, st + 1, d1, vel, ch))
                else:
                    info["unmatched"] += 1
        # any note left open (malformed file) is closed at the last tick seen
        for (ch, pitch), q in open_q.items():
            for st, vel in q:
                info["unmatched"] += 1
                if tick > st:
                    notes.append((st, tick, pitch, vel, ch))

    tempos.sort()
    notes.sort(key=lambda n: (n[0], n[2], n[1]))
    return fmt, division, notes, tempos, info


def tick_to_frame_fn(division, tempos):
    """Return tick -> 60 fps frame (round half up) respecting the tempo map."""
    import bisect
    tempo_at = [(0, 500000)]  # default 120 BPM until the first tempo event
    for t, us in tempos:
        if t == 0:
            tempo_at[0] = (0, us)
        else:
            tempo_at.append((t, us))
    ticks = [t for t, _ in tempo_at]
    # prefix sums of tick -> seconds in exact integer microseconds*numerator
    # sec(t) = sum over segments of (dt / division) * (us / 1e6)
    frame_cache = {}

    def tick_to_frame(tick):
        if tick in frame_cache:
            return frame_cache[tick]
        idx = bisect.bisect_right(ticks, tick) - 1
        sec_num = 0
        for k in range(idx + 1):
            seg_start = ticks[k]
            seg_end = ticks[k + 1] if k + 1 < len(ticks) else tick
            span = min(tick, seg_end) - seg_start
            if span <= 0:
                continue
            sec_num += span * tempo_at[k][1]  # in 1e-6 s / division
        # frames = sec * 60 = sec_num * 60 / (division * 1e6)
        num = sec_num * FRAMES_PER_SECOND * 2 + division * 1000000
        den = division * 2000000
        fr = num // den
        frame_cache[tick] = fr
        return fr

    return tick_to_frame


# ----------------------------------------------------------------- conversion

def clean_notes(raw_events):
    """v1.1.2 Clean Melody Edition: filter + arrange the raw Basic Pitch notes
    into a clean 3-voice mix (1 LEAD + 1 BASS + 0..1 MID).

    raw_events: list of dicts with frame, midi, dur, vel.
    Returns (kept, report):
      kept   = sorted list of dicts with frame, midi, dur, vel, role
               (role is "LEAD", "BASS" or "MID")
      report = dict with drop / role counters for the header comments
    """
    report = {"raw": len(raw_events), "ghost": 0, "blip": 0, "overtone": 0,
              "clutter": 0, "lead": 0, "bass": 0, "mid": 0}

    # 1. drop quiet ghost / bleed notes
    evs = []
    for e in raw_events:
        if e["vel"] < CLEAN_VEL_MIN:
            report["ghost"] += 1
            continue
        evs.append({"frame": e["frame"], "midi": e["midi"],
                    "dur": e["dur"], "vel": e["vel"]})

    # 2. drop short stray blips unless they are loud
    step = []
    for e in evs:
        if e["dur"] < CLEAN_BLIP_DUR and e["vel"] < CLEAN_BLIP_VEL:
            report["blip"] += 1
            continue
        step.append(e)
    evs = step

    # 3. overtone bleed: an octave or double-octave twin starting within a
    #    couple of frames is the same pitch class; drop the weaker copy
    n = len(evs)
    keep = [True] * n
    for i in range(n):
        if not keep[i]:
            continue
        a = evs[i]
        for j in range(i + 1, n):
            b = evs[j]
            if b["frame"] > a["frame"] + CLEAN_OCTAVE_WINDOW:
                break
            if abs(a["midi"] - b["midi"]) not in (12, 24):
                continue
            if a["vel"] >= b["vel"]:
                if a["vel"] - b["vel"] >= CLEAN_OCTAVE_DIFF and keep[j]:
                    keep[j] = False
                    report["overtone"] += 1
            elif b["vel"] - a["vel"] >= CLEAN_OCTAVE_DIFF:
                keep[i] = False
                report["overtone"] += 1
                break
    evs = [e for e, k in zip(evs, keep) if k]
    report["after_filters"] = len(evs)

    # 4. arrange the survivors on three monophonic roles.  Each role is one
    #    sounding note at a time (a new onset cuts the previous note of the
    #    same role right at the new onset = legato mono synth), so the table
    #    can never have more than CLEAN_POLYPHONY (3) notes sounding at once.
    by_frame = {}
    for e in evs:
        by_frame.setdefault(e["frame"], []).append(e)

    kept = []
    active = {"LEAD": None, "BASS": None, "MID": None}

    def flush(role):
        v = active[role]
        if v is not None:
            kept.append(v)
            active[role] = None

    for f in sorted(by_frame):
        for role in ("LEAD", "BASS", "MID"):
            v = active[role]
            if v is not None and v["end"] <= f:
                flush(role)

        cand = sorted(by_frame[f], key=lambda e: (-e["vel"], -e["midi"], e["dur"]))
        hi = [e for e in cand if e["midi"] >= CLEAN_LEAD_MIN]
        lead = max(hi, key=lambda e: (e["midi"], e["vel"])) if hi else None
        lo = [e for e in cand if e["midi"] <= CLEAN_BASS_MAX]
        bass = min(lo, key=lambda e: (e["midi"], -e["vel"])) if lo else None
        rest = [e for e in cand
                if e is not lead and e is not bass
                and e["vel"] >= CLEAN_MID_VEL
                and CLEAN_BASS_MAX < e["midi"] <= CLEAN_MID_MAX]
        mid = max(rest, key=lambda e: (e["vel"], e["midi"])) if rest else None

        for role, c in (("LEAD", lead), ("BASS", bass), ("MID", mid)):
            if c is None:
                continue
            cur = active[role]
            if cur is not None:
                # the role is still sounding: MID only replaces a softer
                # harmony note; LEAD / BASS take the new note (a 1-frame
                # duplicate is ignored so no note gets cut below 2 frames).
                if role == "MID" and c["vel"] <= cur["vel"]:
                    continue
                if f - cur["frame"] < MIN_DUR_FRAMES:
                    continue
                cur["dur"] = f - cur["frame"]
                kept.append(cur)
            active[role] = {"frame": f, "midi": c["midi"], "dur": c["dur"],
                            "vel": c["vel"], "role": role,
                            "end": f + c["dur"]}
    for role in ("LEAD", "BASS", "MID"):
        flush(role)

    kept.sort(key=lambda e: (e["frame"], e["midi"], e["dur"], e["vel"]))
    for e in kept:
        if e["role"] == "LEAD":
            report["lead"] += 1
        elif e["role"] == "BASS":
            report["bass"] += 1
        else:
            report["mid"] += 1
    report["kept"] = len(kept)
    report["clutter"] = report["after_filters"] - len(kept)
    return kept, report


def convert(midi_path, clean=True):
    with open(midi_path, "rb") as f:
        data = f.read()
    fmt, division, raw_notes, tempos, info = parse_smf(data)
    tick_to_frame = tick_to_frame_fn(division, tempos)

    raw_events = []
    clamped_short = 0
    for st, en, midi, vel, ch in raw_notes:
        f0 = tick_to_frame(st)
        f1 = tick_to_frame(en)
        dur = f1 - f0
        if dur < MIN_DUR_FRAMES:
            dur = MIN_DUR_FRAMES
            clamped_short += 1
        if dur > MAX_DUR_FRAMES:
            dur = MAX_DUR_FRAMES
        raw_events.append({
            "frame": f0, "midi": midi, "dur": dur, "vel": vel,
            "tick": st, "end_tick": en,
        })
    raw_events.sort(key=lambda e: (e["frame"], e["tick"], e["midi"], e["end_tick"]))

    # the raw transcription sets the song length (02:45 = 9,900 frames); the
    # cleaned mix keeps that exact total even if its last note ends earlier
    raw_last_end_frame = max(e["frame"] + e["dur"] for e in raw_events)
    total_frames = raw_last_end_frame + 10  # small tail after the last note-off

    if clean:
        events, report = clean_notes(raw_events)
        last_end_frame = max(e["frame"] + e["dur"] for e in events)
        if last_end_frame + 10 > total_frames:
            total_frames = last_end_frame + 10
        energy_scale = CLEAN_ENERGY_SCALE
    else:
        events = raw_events
        last_end_frame = raw_last_end_frame
        report = {"raw": len(raw_events), "ghost": 0, "blip": 0, "overtone": 0,
                  "after_filters": len(raw_events), "clutter": 0,
                  "lead": 0, "bass": 0, "mid": 0, "kept": len(raw_events)}
        energy_scale = 3.5

    # 64-bin energy overview: average number of sounding voices per bin, 0..15
    energy = [0] * ENERGY_BINS
    for b in range(ENERGY_BINS):
        a = (b * total_frames) // ENERGY_BINS
        z = ((b + 1) * total_frames) // ENERGY_BINS
        if z <= a:
            z = a + 1
        # integrate note overlaps against [a, z)
        acc = 0
        for e in events:
            s = e["frame"]
            t = s + e["dur"]
            lo = max(a, s)
            hi = min(z, t)
            if hi > lo:
                acc += hi - lo
        avg = acc / float(z - a)
        lvl = int(avg * energy_scale + 0.5)
        energy[b] = max(0, min(15, lvl))

    stats = {
        "bytes": len(data),
        "sha256": hashlib.sha256(data).hexdigest(),
        "format": fmt,
        "division": division,
        "tempos": tempos,
        "info": info,
        "clean": clean,
        "report": report,
        "raw_count": len(raw_events),
        "count": len(events),
        "last_end_frame": last_end_frame,
        "total_frames": total_frames,
        "clamped_short": clamped_short,
        "min_midi": min(e["midi"] for e in events),
        "max_midi": max(e["midi"] for e in events),
        "min_vel": min(e["vel"] for e in events),
        "max_vel": max(e["vel"] for e in events),
        "name": os.path.basename(midi_path),
    }
    return events, energy, stats


def secs(frames):
    return frames / float(FRAMES_PER_SECOND)


def mmss(frames):
    s = frames // FRAMES_PER_SECOND
    return "%02d:%02d" % (s // 60, s % 60)


def emit_header(events, energy, stats, out_path):
    c = stats["count"]
    # check same-frame clusters for documentation
    max_same_frame = 1
    run = 1
    for i in range(1, len(events)):
        if events[i]["frame"] == events[i - 1]["frame"]:
            run += 1
            max_same_frame = max(max_same_frame, run)
        else:
            run = 1

    rep = stats["report"]
    clean = stats["clean"]

    L = []
    A = L.append
    A("/*")
    if clean:
        A(" * song_jump_dash.h - TREVOR BEAT DS v1.1.2 SONG mode: CLEAN MELODY edition")
    else:
        A(" * song_jump_dash.h - TREVOR BEAT DS v1.1.0 SONG mode: raw MIDI performance data")
    A(" *")
    A(" * !!! GENERATED FILE - do not edit by hand !!!")
    A(" * Regenerate with:  python3 tools/midi2c.py <input.mid> source/song_jump_dash.h")
    A(" *")
    A(" * Source song : \"픽셀 속 점프 대시 (Remastered)\"")
    A(" * Source file : %s (%d bytes)" % (stats["name"], stats["bytes"]))
    A(" * SHA-256     : %s" % stats["sha256"])
    A(" * Transcription: Spotify Basic Pitch -> Standard MIDI File")
    A(" * SMF         : format %d, %d tracks, ppq = %d, tempo = default 500000 us/qn (120 BPM)"
      % (stats["format"], stats["info"]["tracks"], stats["division"]))
    A(" * Raw notes   : %d note-on / %d note-off paired FIFO -> %d Basic Pitch notes"
      % (stats["info"]["note_on"], stats["info"]["note_off"], stats["raw_count"]))
    if clean:
        A(" * Clean mix   : %d raw -> %d clean notes (v1.1.2 Clean Melody Edition)"
          % (rep["raw"], rep["kept"]))
        A(" *               - %d quiet ghost notes dropped (vel < %d)"
          % (rep["ghost"], CLEAN_VEL_MIN))
        A(" *               - %d short stray blips dropped (dur < %d frames, vel < %d)"
          % (rep["blip"], CLEAN_BLIP_DUR, CLEAN_BLIP_VEL))
        A(" *               - %d octave / double-octave overtone twins dropped"
          % rep["overtone"])
        A(" *               - %d inner-voice / duplicate clutter notes dropped"
          % rep["clutter"])
        A(" *               - roles: %d LEAD (highest >= %d) + %d BASS (lowest <= %d)"
          " + %d MID (vel >= %d, midi %d..%d)"
          % (rep["lead"], CLEAN_LEAD_MIN, rep["bass"], CLEAN_BASS_MAX,
             rep["mid"], CLEAN_MID_VEL, CLEAN_BASS_MAX + 1, CLEAN_MID_MAX))
    A(" * Pitch range : %d..%d (%s..%s), velocity %d..%d"
      % (stats["min_midi"], stats["max_midi"], note_name(stats["min_midi"]),
         note_name(stats["max_midi"]), stats["min_vel"], stats["max_vel"]))
    A(" * Timing      : 960 ticks = 1 s (120 BPM) -> 16 ticks = 1 DS frame @ 60 fps")
    A(" *               frame = floor(tick / 16 + 0.5), dur = round((end-start)/16)")
    A(" *               last note-off = frame %d (%.2f s), total = %d frames (%.2f s = %s)"
      % (stats["last_end_frame"], secs(stats["last_end_frame"]), stats["total_frames"],
         secs(stats["total_frames"]), mmss(stats["total_frames"])))
    A(" * Durations   : %d notes shorter than 1 frame were lifted to %d frames; max %d frames"
      % (stats["clamped_short"], MIN_DUR_FRAMES, MAX_DUR_FRAMES))
    if clean:
        A(" * Polyphony   : up to %d clean notes share one onset frame; at most %d notes sound"
          % (max_same_frame, CLEAN_POLYPHONY))
        A(" *               at once (1 LEAD melody + 1 BASS anchor + 0..1 MID harmony).")
        A(" *               The runtime's 6 PSG voice slots always find a free slot, so no")
        A(" *               clean note is ever dropped.")
    else:
        A(" * Polyphony   : up to %d clipped note-ons share one rounded frame; the runtime keeps"
          % max_same_frame)
        A(" *               6 voices (lowest bass anchor + highest/loudest melody notes).")
    A(" * Table size  : %d events x sizeof(SongEvent)=6 = %d bytes of const ROM data"
      % (c, c * 6))
    A(" */")
    A("#ifndef TREVOR_BEAT_SONG_JUMP_DASH_H")
    A("#define TREVOR_BEAT_SONG_JUMP_DASH_H")
    A("")
    A("#include <stdint.h>")
    A("")
    if clean:
        A("#define SONG_JUMP_DASH_TITLE \"JUMP DASH (CLEAN)\"")
        A("#define SONG_RAW_NOTE_COUNT %d" % stats["raw_count"])
        A("#define SONG_CLEAN_VOICES %d" % CLEAN_POLYPHONY)
    else:
        A("#define SONG_JUMP_DASH_TITLE \"JUMP DASH (FULL MIDI)\"")
        A("#define SONG_RAW_NOTE_COUNT %d" % stats["raw_count"])
        A("#define SONG_CLEAN_VOICES 6")
    A("#define SONG_EVENT_COUNT %d" % c)
    A("#define SONG_LAST_NOTE_END_FRAME %d" % stats["last_end_frame"])
    A("#define SONG_TOTAL_FRAMES %d" % stats["total_frames"])
    A("#define SONG_ENERGY_BINS %d" % ENERGY_BINS)
    A("")
    A("/* 64-bin timeline overview: average simultaneous voices per bin, 0..15 */")
    A("static const uint8_t song_jump_dash_energy[SONG_ENERGY_BINS] = {")
    for i in range(0, ENERGY_BINS, 16):
        A("    " + ", ".join("%d" % v for v in energy[i:i + 16]) + ("," if i + 16 < ENERGY_BINS else ""))
    A("};")
    A("")
    A("/* { frame @60fps, midi pitch, length in frames, MIDI velocity } sorted by frame */")
    A("static const SongEvent song_jump_dash_events[SONG_EVENT_COUNT] = {")
    for i in range(0, c, 4):
        chunk = events[i:i + 4]
        parts = ["{ %d, %d, %d, %d }" % (e["frame"], e["midi"], e["dur"], e["vel"]) for e in chunk]
        A("    " + ", ".join(parts) + ",")
    A("};")
    A("")
    A("#endif /* TREVOR_BEAT_SONG_JUMP_DASH_H */")
    A("")

    with open(out_path, "w", encoding="utf-8") as f:
        f.write("\n".join(L))
    return max_same_frame


def main():
    args = sys.argv[1:]
    clean = True
    if args and args[0] == "--raw":
        clean = False
        args = args[1:]
    if len(args) != 2:
        sys.stderr.write("usage: %s [--raw] <input.mid> <output.h>\n" % sys.argv[0])
        return 2
    events, energy, stats = convert(args[0], clean=clean)
    max_same_frame = emit_header(events, energy, stats, args[1])
    rep = stats["report"]
    print("midi2c: %s -> %s" % (args[0], args[1]))
    if clean:
        print("  clean mix       : %d raw -> %d clean notes (ghost %d, blip %d, overtone %d, clutter %d)"
              % (rep["raw"], rep["kept"], rep["ghost"], rep["blip"], rep["overtone"], rep["clutter"]))
        print("  roles           : %d LEAD + %d BASS + %d MID (max %d simultaneous)"
              % (rep["lead"], rep["bass"], rep["mid"], CLEAN_POLYPHONY))
    print("  notes converted : %d (note-on %d, note-off %d, unmatched %d)"
          % (stats["count"], stats["info"]["note_on"], stats["info"]["note_off"], stats["info"]["unmatched"]))
    print("  pitch range     : %d..%d (%s..%s)  vel %d..%d"
          % (stats["min_midi"], stats["max_midi"], note_name(stats["min_midi"]),
             note_name(stats["max_midi"]), stats["min_vel"], stats["max_vel"]))
    print("  timing          : last note-off frame %d (%.2f s), total %d frames (%s)"
          % (stats["last_end_frame"], secs(stats["last_end_frame"]), stats["total_frames"],
             mmss(stats["total_frames"])))
    print("  durations       : %d lifted to %d frames, cap %d"
          % (stats["clamped_short"], MIN_DUR_FRAMES, MAX_DUR_FRAMES))
    print("  max same-frame  : %d note-ons" % max_same_frame)
    print("  array bytes     : %d x 6 = %d bytes" % (stats["count"], stats["count"] * 6))
    return 0


if __name__ == "__main__":
    sys.exit(main())
