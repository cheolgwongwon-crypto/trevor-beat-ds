#!/usr/bin/env python3
"""midi2c.py - Standard MIDI File -> TREVOR BEAT DS v1.1 SONG mode C header.

Pure Python standard library (no mido / numpy needed).

    python3 tools/midi2c.py <input.mid> source/song_jump_dash.h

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
* Builds a 64-bin "energy overview" (average simultaneous voices per bin,
  scaled to 0..15) for the timeline graph in the UI.
* The runtime (source/game.c) performs the 6-voice polyphony selection with
  the bass-anchor + highest/loudest-melody policy, so the table keeps all
  2,030 notes untouched.
"""
import hashlib
import os
import struct
import sys

FRAMES_PER_SECOND = 60
MIN_DUR_FRAMES = 2
MAX_DUR_FRAMES = 255
ENERGY_BINS = 64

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

def convert(midi_path):
    with open(midi_path, "rb") as f:
        data = f.read()
    fmt, division, raw_notes, tempos, info = parse_smf(data)
    tick_to_frame = tick_to_frame_fn(division, tempos)

    events = []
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
        events.append({
            "frame": f0, "midi": midi, "dur": dur, "vel": vel,
            "tick": st, "end_tick": en,
        })
    events.sort(key=lambda e: (e["frame"], e["tick"], e["midi"], e["end_tick"]))

    last_end_frame = max(tick_to_frame(e["end_tick"]) for e in events)
    total_frames = last_end_frame + 10  # small tail after the last note-off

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
        lvl = int(avg * 3.5 + 0.5)
        energy[b] = max(0, min(15, lvl))

    stats = {
        "bytes": len(data),
        "sha256": hashlib.sha256(data).hexdigest(),
        "format": fmt,
        "division": division,
        "tempos": tempos,
        "info": info,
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

    L = []
    A = L.append
    A("/*")
    A(" * song_jump_dash.h - TREVOR BEAT DS v1.1.0 SONG mode: full MIDI performance data")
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
    A(" * Note events : %d note-on / %d note-off paired FIFO -> %d notes converted"
      % (stats["info"]["note_on"], stats["info"]["note_off"], c))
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
    A("#define SONG_JUMP_DASH_TITLE \"JUMP DASH (FULL MIDI)\"")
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
    if len(sys.argv) != 3:
        sys.stderr.write("usage: %s <input.mid> <output.h>\n" % sys.argv[0])
        return 2
    events, energy, stats = convert(sys.argv[1])
    max_same_frame = emit_header(events, energy, stats, sys.argv[2])
    print("midi2c: %s -> %s" % (sys.argv[1], sys.argv[2]))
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
