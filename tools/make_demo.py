# Synthesizes a 19s demo song for MEQUAVAMP: 100 BPM, Am-F-C-G,
# four-on-floor kick, snare, hats, bass, pad chords, pentatonic melody.
import math, wave, struct, random

SR = 44100
BPM = 100.0
BEAT = 60.0 / BPM          # 0.6 s
BAR = BEAT * 4             # 2.4 s
BARS = 8
DUR = BAR * BARS           # 19.2 s
N = int(SR * DUR)

# Am F C G  (roots, chord tones)
PROG = [
    (110.00, [220.00, 261.63, 329.63]),   # Am: A3 C4 E4
    (87.31,  [174.61, 220.00, 261.63]),   # F:  F3 A3 C4
    (130.81, [261.63, 329.63, 392.00]),   # C:  C4 E4 G4
    (98.00,  [196.00, 246.94, 293.66]),   # G:  G3 B3 D4
]
PENTA = [220.00, 261.63, 293.66, 329.63, 392.00, 440.00, 523.25]  # A minor pentatonic

L = [0.0] * N
R = [0.0] * N

def add(sig, start, end, pan=0.0):
    # pan -1..1
    gl = math.cos((pan + 1) * math.pi / 4)
    gr = math.sin((pan + 1) * math.pi / 4)
    i0 = max(0, int(start * SR))
    i1 = min(N, int(end * SR), i0 + len(sig))
    for i in range(i0, i1):
        s = sig[i - i0]
        L[i] += s * gl
        R[i] += s * gr

def env_ad(n, a, d):
    # attack-decay envelope, len n
    out = []
    na = max(1, int(a * SR))
    for i in range(n):
        if i < na:
            out.append(i / na)
        else:
            out.append(math.exp(-4.0 * (i - na) / max(1, (n - na))))
    return out

# ---- kick: every beat ----
kn = int(0.12 * SR)
kick_phase = 0.0
kick = []
for i in range(kn):
    t = i / SR
    f = 45 + 75 * math.exp(-t * 28)
    kick_phase += 2 * math.pi * f / SR
    kick.append(math.sin(kick_phase) * math.exp(-t * 22) * 0.95)
for b in range(int(DUR / BEAT)):
    add(kick, b * BEAT, b * BEAT + 0.12, 0.0)

# ---- snare: beats 2 & 4 ----
random.seed(7)
sn_n = int(0.16 * SR)
snare = []
for i in range(sn_n):
    t = i / SR
    noise = (random.random() * 2 - 1) * math.exp(-t * 30) * 0.5
    tone = math.sin(2 * math.pi * 190 * t) * math.exp(-t * 38) * 0.35
    snare.append(noise + tone)
for bar in range(BARS):
    for beat in (1, 3):
        t0 = bar * BAR + beat * BEAT
        add(snare, t0, t0 + 0.16, 0.0)

# ---- hats: 8ths, short bright noise ----
hat_n = int(0.035 * SR)
prev = 0.0
hat = []
for i in range(hat_n):
    x = random.random() * 2 - 1
    hp = x - prev  # crude highpass
    prev = x
    hat.append(hp * math.exp(-i / SR * 130) * 0.30)
for e in range(int(DUR / (BEAT / 2))):
    t0 = e * BEAT / 2
    add(hat, t0, t0 + 0.035, 0.35 if e % 2 else -0.35)

# ---- bass: 8th-note root pulses ----
for bar in range(BARS):
    root, _ = PROG[bar % 4]
    for e in range(8):
        t0 = bar * BAR + e * BEAT / 2
        f = root / 2  # bass octave down
        n = int(0.22 * SR)
        sig = []
        for i in range(n):
            t = i / SR
            s = math.sin(2 * math.pi * f * t) + 0.45 * math.sin(4 * math.pi * f * t)
            sig.append(s * math.exp(-t * 9) * 0.5)
        add(sig, t0, t0 + 0.22, 0.0)

# ---- pad chords: per bar, detuned saw stack ----
for bar in range(BARS):
    _, tones = PROG[bar % 4]
    n = int(BAR * SR)
    sig = [0.0] * n
    for tone in tones:
        for det, pan in ((-0.7, -0.5), (0.7, 0.5)):
            f = tone * (2 ** (det / 1200.0))
            ph = random.random() * 6.28
            for i in range(n):
                t = i / SR
                # saw-ish: sum of harmonics
                s = 0.0
                for k in (1, 2, 3, 4, 5):
                    s += math.sin(2 * math.pi * f * k * t + ph * k) / k
                sig[i] += s * 0.028
    # slow attack/release
    for i in range(n):
        t = i / SR
        a = min(1.0, t / 0.25)
        r = min(1.0, (BAR - t) / 0.3)
        sig[i] *= a * r
    add(sig, bar * BAR, (bar + 1) * BAR, 0.0)

# ---- melody: pentatonic arp, square-ish ----
melody = []
random.seed(21)
notes = []
for bar in range(BARS):
    # deterministic-ish pattern per bar
    base = [0, 2, 4, 2, 5, 4, 2, 0]
    for e in range(8):
        if random.random() < 0.25:
            continue
        idx = base[e] + (bar % 2)
        notes.append((bar * BAR + e * BEAT / 2, PENTA[idx % len(PENTA)]))
for t0, f in notes:
    n = int(0.24 * SR)
    sig = []
    ph = 0.0
    for i in range(n):
        t = i / SR
        s = 0.0
        for k in (1, 3, 5, 7):
            s += math.sin(2 * math.pi * f * k * t) / k
        e = min(1.0, t / 0.01) * math.exp(-t * 7)
        sig.append(s * 0.30 * e)
    add(sig, t0, t0 + 0.24, 0.15)

# ---- master: soft clip + normalize + fades ----
peak = max(max(abs(x) for x in L), max(abs(x) for x in R))
gain = 0.89 / peak if peak > 0 else 1.0
fade = int(0.03 * SR)
out = array_mod = []
frames = bytearray()
for i in range(N):
    l = math.tanh(L[i] * gain * 1.1)
    r = math.tanh(R[i] * gain * 1.1)
    if i < fade:
        l *= i / fade; r *= i / fade
    if i > N - fade:
        l *= (N - i) / fade; r *= (N - i) / fade
    frames += struct.pack("<hh", int(l * 32767), int(r * 32767))

with wave.open(r"C:\Users\shrap\mequavamp\testdemo.wav", "wb") as w:
    w.setnchannels(2)
    w.setsampwidth(2)
    w.setframerate(SR)
    w.writeframes(bytes(frames))
print("wrote testdemo.wav", DUR, "s")
