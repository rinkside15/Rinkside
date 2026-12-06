"""PS3 loading-screen loops (EA ABKC banks with EA-XAS sound) made playable by the 360 game.

    python tools/content/abk_convert.py <ps3 loadloopNNN.abk> <360 loadloopNNN.abk> <out.abk>
                                [--max-seconds N] [--wav <decoded.wav>]

A PS3 pack's loops hold EA-XAS (codec 4); the game's own hold EA-XMA (codec 3). The 360 build
has decoders for both (and PCM, EALayer3; its codec registry at 0x83B42DF0: EXm0, P6B0, Xas1,
EL31 ...), yet a PS3 bank plays as silence: the part of the bank before the sound (its playback
program and pointer tables) is laid out per platform. So the game's own 360 bank is kept and
only its S10A sound (header and data) is replaced by the PS3 one, still EA-XAS. (Rig, 2026-11-13:
the PS3 bank as it is, or rewritten to PCM16BE, plays silence; the 360 bank with the PS3's XAS
sound plays it.) The sound is decoded once anyway, to check it (stereo music correlates):

    ABKC header (0x14 file size, 0x24 the trailing tables' offset from S10A, 0x30.. offsets of
                 the trailing tables)
    ... "S10A" (one sound; u32 +0x0C: the sound header's offset from S10A)
    sound header: u32 codec<<24 | (channels-1)<<18 | rate, u32 flags<<28 | samples,
                  u32 loop start, u32 size, u32 loop end; then the data
    trailing tables (absolute offsets to their name strings), from header 0x30 on

The 360's banks count the size field from the field itself to the tables (the size and loop
end words, the data, padding); the PS3's count the data only and pad to 4. The converted bank
follows the 360's. The tables move by the size change, and so does every u32 of the header and
of the tables that points at or past them.

EA-XAS v1 (ffmpeg adpcm_ea_xas): per channel, 0x4C bytes per 128 samples, the channels'
frames one after another. Four 4-byte headers (LE16 a: coefficient index in the low 4 bits,
the first sample in the rest; LE16 b: shift 20 - low 4 bits, the second sample), then 15 rows
of 4 bytes, one byte per subframe of 32 samples, two 4-bit deltas each.
"""
import argparse
import array
import struct
import sys

TABLE = (0, 240, 460, 392, 0, 0, -208, -220, 0, 1, 3, 4, 7, 8, 10, 11, 0, -1, -3, -4)  # ffmpeg ea_adpcm_table
FRAME, FRAME_SAMPLES = 0x4C, 128
CODEC_XAS = 4


def u32(d, at):
    return struct.unpack_from(">I", d, at)[0]


def s16le(d, at):
    return struct.unpack_from("<h", d, at)[0]


def decode_frame(d, at, out):
    """One channel's 0x4C-byte frame into out (a list of 128 ints)."""
    coef = [None] * 4
    shift = [0] * 4
    for n in range(4):
        a = s16le(d, at + 4 * n)
        b = s16le(d, at + 4 * n + 2)
        coef[n] = (TABLE[a & 0x0F], TABLE[(a & 0x0F) + 4])
        out[n * 32] = a & ~0x0F
        shift[n] = 20 - (b & 0x0F)
        out[n * 32 + 1] = b & ~0x0F
    for m in range(2, 32, 2):
        row = at + 16 + (m // 2 - 1) * 4
        for n in range(4):
            byte = d[row + n]
            c0, c1 = coef[n]
            i = n * 32 + m
            hi = byte >> 4
            hi = hi - 16 if hi > 7 else hi
            s = ((hi << shift[n]) + out[i - 1] * c0 + out[i - 2] * c1 + 0x80) >> 8
            s = -32768 if s < -32768 else 32767 if s > 32767 else s
            out[i] = s
            lo = byte & 0x0F
            lo = lo - 16 if lo > 7 else lo
            s = ((lo << shift[n]) + s * c0 + out[i - 1] * c1 + 0x80) >> 8
            out[i + 1] = -32768 if s < -32768 else 32767 if s > 32767 else s


def decode_xas(d, start, size, channels, samples):
    """Interleaved PCM (array of int16) of an EA-XAS stream."""
    pcm = array.array("h", bytes(2 * channels * samples))
    frame = [0] * FRAME_SAMPLES
    # A pack's last frame can be cut short (loadloop002: 8 bytes): zeros stand in for the rest.
    need = -(-samples // FRAME_SAMPLES) * FRAME * channels
    if need > size:
        if need - size > FRAME * channels:
            raise ValueError("the XAS data is %d bytes short" % (need - size))
        d = d[:start + size] + bytes(need - size)
        size = need
    at, done = start, 0
    while done < samples and at + FRAME * channels <= start + size:
        n = min(FRAME_SAMPLES, samples - done)
        for ch in range(channels):
            decode_frame(d, at + ch * FRAME, frame)
            base = done * channels + ch
            pcm[base:base + n * channels:channels] = array.array("h", frame[:n])
        at += FRAME * channels
        done += n
    if done < samples:
        raise ValueError("the XAS data ends after %d of %d samples" % (done, samples))
    return pcm


def lr_correlation(pcm, channels):
    if channels != 2:
        return 1.0
    step = max(1, len(pcm) // 2 // 200000)
    sl = sr = sll = srr = slr = 0.0
    n = 0
    for i in range(0, len(pcm) - 1, 2 * step):
        l, r = pcm[i], pcm[i + 1]
        sl += l; sr += r; sll += l * l; srr += r * r; slr += l * r; n += 1
    cov = slr / n - sl / n * sr / n
    vl, vr = sll / n - (sl / n) ** 2, srr / n - (sr / n) ** 2
    return cov / ((vl * vr) ** 0.5 + 1e-9)


def layout(d):
    """(S10A offset, sound header offset, the 5 header words, data offset, tables offset) of a bank."""
    if d[:4] != b"ABKC":
        raise ValueError("not an ABKC bank")
    if d.count(b"S10A") != 1:
        raise ValueError("expected one S10A sound table")
    s10a = d.index(b"S10A")
    snr = s10a + u32(d, s10a + 0x0C)
    words = list(struct.unpack_from(">5I", d, snr))
    data, tables = snr + 0x14, u32(d, 0x30)
    if u32(d, 0x14) != len(d):
        raise ValueError("the header's file size (0x14) is not the file's")
    if not data < tables < len(d) or u32(d, 0x24) != tables - s10a:
        raise ValueError("unexpected layout: tables at %#x, sound data at %#x" % (tables, data))
    return s10a, snr, words, data, tables


def convert(ps3, base, max_seconds=0.0):
    """The 360 bank `base` with its sound replaced by the PS3 bank's (EA-XAS) sound.

    The 360 and PS3 banks lay out the sound's playback program and tables differently, and
    the 360 player only takes its own: so the 360 bank is kept whole and only the S10A sound
    (header and data) comes from the PS3 bank, as EA-XAS (the 360 build has the Xas1 decoder)."""
    _, psnr, (word, flags_samples, loop_start, _, loop_end), pdata, ptables = layout(ps3)
    pcodec, channels, rate = (word >> 24) & 0x0F, ((word >> 18) & 0x3F) + 1, word & 0x3FFFF
    samples = flags_samples & 0x0FFFFFFF
    if pcodec != CODEC_XAS:
        raise ValueError("codec %d, not EA-XAS (4): nothing to convert" % pcodec)
    pcm = decode_xas(ps3, pdata, ptables - pdata, channels, samples)
    if max_seconds and samples > int(max_seconds * rate):
        # Shorter: the loop now ends (and wraps) at the cut, on a whole XAS frame.
        samples = int(max_seconds * rate) // FRAME_SAMPLES * FRAME_SAMPLES
        pcm = pcm[:samples * channels]
        flags_samples = (flags_samples & 0xF0000000) | samples
        loop_end = samples if loop_end else 0
    frames = -(-samples // FRAME_SAMPLES)
    sound = (ps3[pdata:ptables] + bytes(FRAME * channels))[:frames * FRAME * channels]
    sound += bytes(8)  # as the 360's banks: the size field counts 8 bytes more than the data

    bs10a, bsnr, _, _, btables = layout(base)
    out = bytearray(base[:bsnr])
    out += struct.pack(">5I", word, flags_samples, loop_start, len(sound),
                       loop_end)
    out += sound
    out += bytes(-len(out) % 4)
    delta = len(out) - btables
    out += base[btables:]
    shifted = []
    for at in list(range(0, 0x40, 4)) + list(range(btables + delta, len(out) - 3, 4)):
        v = u32(out, at)
        if btables <= v <= len(base):
            struct.pack_into(">I", out, at, v + delta)
            shifted.append(at)
    struct.pack_into(">I", out, 0x24, u32(base, 0x24) + delta)  # the tables' offset from S10A
    if u32(out, 0x14) != len(out):
        raise ValueError("file size field not updated")
    return bytes(out), dict(channels=channels, rate=rate, samples=samples, loop=bool(flags_samples >> 29 & 1),
                            pcm=pcm, shifted=len(shifted), old=len(ps3), new=len(out))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("src", help="the PS3 pack's loadloopNNN.abk")
    ap.add_argument("base", help="the game's own (360) loadloopNNN.abk of the same name")
    ap.add_argument("dst")
    ap.add_argument("--wav", help="also write the decoded sound as a WAV, to listen to")
    ap.add_argument("--max-seconds", type=float, default=0.0, help="cut the loop to this length")
    a = ap.parse_args()
    out, info = convert(open(a.src, "rb").read(), open(a.base, "rb").read(), a.max_seconds)
    corr = lr_correlation(info["pcm"], info["channels"])
    print("%s: EA-XAS %d ch %d Hz, %d samples (%.1f s%s) -> the 360 bank; %d -> %d bytes; %d offsets "
          "moved; L/R correlation %.2f" % (a.src.replace("\\", "/").split("/")[-1], info["channels"], info["rate"],
                                           info["samples"], info["samples"] / info["rate"],
                                           ", loops" if info["loop"] else "", info["old"],
                                           info["new"], info["shifted"], corr))
    if info["channels"] == 2 and corr < 0.1:
        raise SystemExit("the decoded channels do not look like stereo music (bad layout?): not written")
    open(a.dst, "wb").write(out)
    if a.wav:
        pcm = info["pcm"]
        body = pcm.tobytes() if sys.byteorder == "little" else array.array("h", pcm).byteswap() or pcm.tobytes()
        ch, rate = info["channels"], info["rate"]
        with open(a.wav, "wb") as f:
            f.write(b"RIFF" + struct.pack("<I", 36 + len(body)) + b"WAVEfmt " +
                    struct.pack("<IHHIIHH", 16, 1, ch, rate, rate * ch * 2, ch * 2, 16) +
                    b"data" + struct.pack("<I", len(body)) + body)


if __name__ == "__main__":
    main()
