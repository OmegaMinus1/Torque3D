#!/usr/bin/env python3
# Copyright (c) Torque3D contributors. MIT licence (see LICENSE.md).
#
# The weather's sounds, made sample by sample from noise and sine waves
# (MIT, its author's own sounds, no recordings). Each loop is seamless (its end faded into its start); thunder is
# played once at a time. Writes .ogg files (through ffmpeg) into Templates/BaseGame/game/core/sfx/weather/.
#
#   python3 Tools/weatherSounds/makeWeatherSounds.py [out-dir]
#
# Fixed seed: the same files each run.

import math, os, random, struct, subprocess, sys, tempfile

RATE = 44100
PI = math.pi
rnd = random.Random(20261218).random


def smoothstep(a, b, x):
    t = min(max((x - a) / (b - a), 0.0), 1.0)
    return t * t * (3.0 - 2.0 * t)


def cycle(t, l, k, ph):
    """A periodic swell over a loop of l seconds (k times round): 0 .. 1 (SndCycle)."""
    return 0.5 + 0.5 * math.sin(2 * PI * t * k / l + ph)


def seam(buf, n, fade):
    """Frames 0 .. n-1 a seamless loop: frames n .. n+fade-1 (made past the end) faded into its start (SndSeam)."""
    for i in range(fade):
        u = (i + 0.5) / fade
        a, b = math.sqrt(u), math.sqrt(1 - u)
        for c in range(2):
            buf[2 * i + c] = buf[2 * i + c] * a + buf[2 * (n + i) + c] * b
    del buf[2 * n:]


def finish(buf, peak):
    """Scaled so the loudest sample is peak (SndFinish)."""
    m = max(abs(x) for x in buf) or 1.0
    k = peak / m
    return [x * k for x in buf]


def wind():
    """Low rumbling noise (white noise smoothed twice) and a faint whistle (a narrow band of noise, its pitch
    wandering), swelling and dropping."""
    L = 8
    n, fade = L * RATE, RATE
    buf = [0.0] * (2 * (n + fade))
    a1 = [0.0, 0.0]; a2 = [0.0, 0.0]; lo = [0.0, 0.0]; bp = [0.0, 0.0]
    for i in range(n + fade):
        t = i / RATE
        g = 0.45 + 0.35 * cycle(t, L, 1, 0) + 0.2 * cycle(t, L, 3, 1.7)
        f = 2 * math.sin(PI * (380 + 170 * math.sin(2 * PI * t * 2 / L + 0.4)) / RATE)
        for c in range(2):
            w = rnd() * 2 - 1
            a1[c] += 0.02 * (w - a1[c]); a2[c] += 0.02 * (a1[c] - a2[c])
            lo[c] += f * bp[c]; hi = w - lo[c] - 0.06 * bp[c]; bp[c] += f * hi
            buf[2 * i + c] = (a2[c] * 7 + bp[c] * 0.012 * cycle(t, L, 2, c * 2.1)) * g
    seam(buf, n, fade)
    return finish(buf, 0.7)


def rain():
    """A hiss (high noise, its top taken off twice) and drops (short ringing pings, a few hundred a second)."""
    L = 6
    n, fade = L * RATE, RATE // 2
    buf = [0.0] * (2 * (n + fade))
    lp = [0.0, 0.0]; lp2 = [0.0, 0.0]; lp3 = [0.0, 0.0]; ph = [0.0, 0.0]; fr = [0.0, 0.0]; amp = [0.0, 0.0]
    for i in range(n + fade):
        for c in range(2):
            w = rnd() * 2 - 1
            lp[c] += 0.3 * (w - lp[c])
            lp2[c] += 0.4 * ((w - lp[c]) - lp2[c])
            lp3[c] += 0.4 * (lp2[c] - lp3[c])
            if rnd() < 260 / RATE:
                fr[c] = 2 * PI * (1400 + 4200 * rnd()) / RATE; amp[c] = 0.15 + 0.6 * rnd() * rnd(); ph[c] = 0.0
            ph[c] += fr[c]; amp[c] *= 0.9965
            buf[2 * i + c] = lp3[c] * 0.9 + math.sin(ph[c]) * amp[c] * 0.5
    seam(buf, n, fade)
    return finish(buf, 0.7)


def surf():
    """Two waves a loop (each rising, breaking bright, washing out in a long hiss) over a low steady wash."""
    L = 12
    def wave(t, at):
        u = t - at
        if u < 0:
            u += L
        return smoothstep(0, 1.3, u) * math.exp(-max(u - 1.3, 0) / 1.9)
    n, fade = L * RATE, RATE
    buf = [0.0] * (2 * (n + fade))
    lo = [0.0, 0.0]; lo2 = [0.0, 0.0]; mid = [0.0, 0.0]
    for i in range(n + fade):
        t = i / RATE
        e = wave(t, 0.4) + 0.8 * wave(t, 6.6)
        for c in range(2):
            w = rnd() * 2 - 1
            lo[c] += 0.05 * (w - lo[c]); lo2[c] += 0.05 * (lo[c] - lo2[c])
            mid[c] += 0.35 * (w - mid[c])
            buf[2 * i + c] = lo2[c] * 5 * (0.25 + 0.75 * e) + mid[c] * 0.45 * e * e
    seam(buf, n, fade)
    return finish(buf, 0.75)


def stream():
    """A soft wash and many small bubbles (each a short tone rising as it rings out)."""
    L, B = 5, 4
    n, fade = L * RATE, RATE // 2
    buf = [0.0] * (2 * (n + fade))
    lp = [0.0, 0.0]; ph = [0.0] * 8; fr = [0.0] * 8; amp = [0.0] * 8; nx = [0, 0]
    for i in range(n + fade):
        for c in range(2):
            w = rnd() * 2 - 1; lp[c] += 0.12 * (w - lp[c])
            if rnd() < 55 / RATE:
                k = c * B + nx[c]; nx[c] = (nx[c] + 1) % B
                fr[k] = 2 * PI * (300 + 1000 * rnd()) / RATE; amp[k] = 0.3 + 0.7 * rnd(); ph[k] = 0.0
            s = lp[c] * 0.5
            for k in range(c * B, c * B + B):
                if amp[k] > 0.001:
                    fr[k] *= 1.00003; ph[k] += fr[k]; amp[k] *= 0.9985
                    s += math.sin(ph[k]) * amp[k] * 0.35
            buf[2 * i + c] = s
    seam(buf, n, fade)
    return finish(buf, 0.6)


def note(buf, at, d, f0, f1, amp, pan):
    """A note of birdsong from frame at: a whistle from f0 to f1 Hz over d s, its overtone faint (SndNote)."""
    m = int(d * RATE); nf = len(buf) // 2; ph = 0.0
    for i in range(m):
        if at + i >= nf:
            return
        u = i / m
        ph += 2 * PI * (f0 + (f1 - f0) * u) / RATE
        e = math.sin(PI * u); e = e * e * amp
        s = (math.sin(ph) + 0.18 * math.sin(2 * ph)) * e
        buf[2 * (at + i)] += s * (1 - pan) * 0.5
        buf[2 * (at + i) + 1] += s * (1 + pan) * 0.5


def birds():
    """Four singers, each its own song (a few notes, whistled or trilled) every few seconds, one far off and faint."""
    L = 12
    buf = [0.0] * (2 * L * RATE)
    for s in range(4):
        base = 2200 + 1600 * rnd(); pan = (s - 1.5) * 0.45 + (rnd() - 0.5) * 0.2; amp = 0.35 if s == 3 else 1.0
        trill = s % 2 == 1
        t = 0.3 + rnd() * 2
        while t < L - 1.6:
            notes = 3 + int(rnd() * 6); x = t
            for _ in range(notes):
                if trill:
                    d = 0.035 + 0.02 * rnd(); f = base * (1 + 0.12 * rnd()); f1 = f * (0.8 + 0.1 * rnd())
                else:
                    d = 0.07 + 0.12 * rnd(); f = base * (0.8 + 0.5 * rnd()); f1 = f * (0.7 + 0.7 * rnd())
                note(buf, int(x * RATE), d, f, f1, amp * (0.6 + 0.4 * rnd()), pan)
                x += d + 0.015 + 0.06 * rnd()
            t = x + 1.8 + 3.2 * rnd()
    return finish(buf, 0.6)


def crickets():
    """Five crickets, each chirping (three or four quick pulses of a high tone) on its own beat, left to right."""
    L = 6
    n = L * RATE
    buf = [0.0] * (2 * n)
    for c in range(5):
        f = 4300 + 900 * rnd(); pan = (c - 2) * 0.4; amp = 0.4 + 0.6 * rnd(); pulses = 3 + int(rnd() * 2)
        beats = 6 + int(rnd() * 6); period = L / beats        # (a whole number of beats a loop: seamless)
        for b in range(beats):
            for k in range(pulses):
                at = int((b * period + math.fmod(c * 0.137, period) + k * 0.03) * RATE); m = int(0.016 * RATE)
                for i in range(m):
                    if at + i < n:
                        u = i / m
                        s = math.sin(2 * PI * f * i / RATE) * math.sin(PI * u) * amp
                        buf[2 * (at + i)] += s * (1 - pan) * 0.5
                        buf[2 * (at + i) + 1] += s * (1 + pan) * 0.5
    return finish(buf, 0.5)


def thunder():
    """A crack, then a long rumble rolling in swells and dying away (played once at a time)."""
    L = 7
    n = L * RATE
    buf = [0.0] * (2 * n)
    lo = [0.0, 0.0]; lo2 = [0.0, 0.0]
    for i in range(n):
        t = i / RATE
        a = 0.006 + 0.08 * math.exp(-t * 5)
        e = smoothstep(0, 0.03, t) * math.exp(-t / 2.3) * (0.55 + 0.45 * math.sin(t * 2.3 + 0.5) * math.sin(t * 0.9 + 1.1))
        for c in range(2):
            w = rnd() * 2 - 1
            lo[c] += a * (w - lo[c]); lo2[c] += a * (lo[c] - lo2[c])
            buf[2 * i + c] = lo2[c] * e
    return finish(buf, 0.9)


def write_ogg(path, buf):
    with tempfile.NamedTemporaryFile(suffix=".wav", delete=False) as tmp:
        frames = len(buf) // 2
        data = struct.pack("<%dh" % len(buf), *(int(max(-1.0, min(1.0, x)) * 32767) for x in buf))
        tmp.write(b"RIFF" + struct.pack("<I", 36 + len(data)) + b"WAVEfmt " +
                  struct.pack("<IHHIIHH", 16, 1, 2, RATE, RATE * 4, 4, 16) + b"data" + struct.pack("<I", len(data)) + data)
        wav = tmp.name
    try:
        subprocess.run(["ffmpeg", "-y", "-loglevel", "error", "-i", wav, "-c:a", "libvorbis", "-q:a", "4", path], check=True)
    finally:
        os.unlink(wav)
    print("%-10s %5.1f s  %s" % (os.path.basename(path), frames / RATE, path))


def main():
    here = os.path.dirname(os.path.abspath(__file__))
    out = sys.argv[1] if len(sys.argv) > 1 else os.path.join(here, "..", "..", "Templates", "BaseGame", "game", "core", "sfx", "weather")
    out = os.path.normpath(out)
    os.makedirs(out, exist_ok=True)
    for name, make in (("wind", wind), ("rain", rain), ("surf", surf), ("stream", stream),
                       ("birds", birds), ("crickets", crickets), ("thunder", thunder)):
        write_ogg(os.path.join(out, name + ".ogg"), make())


if __name__ == "__main__":
    main()
