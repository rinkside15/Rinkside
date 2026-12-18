"""Loudness of a NHL_MIX_DUMP recording (shared/diagnostics/audio_probe.cpp: 48 kHz, 6-channel float WAV).

    python tools/content/mix_loudness.py <mix.wav> <clip.wav> [--from-bytes N] [--to-bytes M] [--window 5] [--clip 30]

From byte N of the file (e.g. its size when the main menu showed), prints the front L/R level
of each window in dBFS and "music windows: <loud>/<all>" (windows above -45 dBFS), and writes
<clip.wav>: the first --clip seconds from there as 16-bit stereo (front L/R), to listen to.
"""
import argparse
import math
import struct
import sys

RATE, CHANNELS, HEADER = 48000, 6, 44
FRAME = CHANNELS * 4


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("mix")
    ap.add_argument("clip")
    ap.add_argument("--from-bytes", type=int, default=0)
    ap.add_argument("--to-bytes", type=int, default=0)
    ap.add_argument("--window", type=float, default=5.0)
    ap.add_argument("--clip-seconds", "--clip", type=float, default=30.0)
    a = ap.parse_args()
    with open(a.mix, "rb") as f:
        data = f.read()
    start = max(HEADER, a.from_bytes)
    start = HEADER + (start - HEADER) // FRAME * FRAME
    end = a.to_bytes if a.to_bytes > start else len(data)
    frames = (min(end, len(data)) - start) // FRAME
    if frames <= 0:
        print("music windows: 0/0 (no audio after the menu showed)")
        return 1
    samples = struct.unpack_from("<%df" % (frames * CHANNELS), data, start)
    per = int(a.window * RATE)
    loud = total = 0
    for w in range(0, frames - per + 1, per):
        acc = 0.0
        for i in range(w, w + per):
            l, r = samples[i * CHANNELS], samples[i * CHANNELS + 1]
            acc += l * l + r * r
        db = 10 * math.log10(acc / (2 * per) + 1e-20)
        total += 1
        loud += db > -45
        print("  %5.0f s  %6.1f dBFS" % (w / RATE, db))
    print("music windows: %d/%d (front L/R above -45 dBFS, %g s windows)" % (loud, total, a.window))
    n = min(frames, int(a.clip_seconds * RATE))
    pcm = bytearray()
    for i in range(n):
        for c in (0, 1):
            v = max(-1.0, min(1.0, samples[i * CHANNELS + c]))
            pcm += struct.pack("<h", int(v * 32767))
    with open(a.clip, "wb") as f:
        f.write(b"RIFF" + struct.pack("<I", 36 + len(pcm)) + b"WAVEfmt " +
                struct.pack("<IHHIIHH", 16, 1, 2, RATE, RATE * 4, 4, 16) + b"data" + struct.pack("<I", len(pcm)) + pcm)
    return 0


if __name__ == "__main__":
    sys.exit(main())
