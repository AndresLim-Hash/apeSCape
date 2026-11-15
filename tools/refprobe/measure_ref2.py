"""Segunda tanda de medidas del referente: cruces, fase, Mono Maker, Spectra, RingMod, Ceiling, detector y Adaptive.

Uso: python measure_ref2.py <RefProbe.exe> <plugin.vst3> <carpeta de salida>
Solo observa entradas y salidas del plugin cargado como en un DAW.
"""
import re
import struct
import subprocess
import sys

import numpy as np

probe, plugin, outdir = sys.argv[1], sys.argv[2], sys.argv[3]
lines = []
OFF = "set:#34=0"          # etapa 1 apagada: se mide el módulo, no el ducking


def log(text=""):
    print(text, flush=True)
    lines.append(text)


def run(*opts):
    wav = f"{outdir}/_tmp.wav"
    res = subprocess.run([probe, plugin, "run", wav, *opts], capture_output=True, text=True, errors="replace")
    declared = re.findall(r"LATENCIA final (-?\d+)", res.stdout)
    with open(wav, "rb") as f:
        raw = f.read()
    rate = struct.unpack("<I", raw[24:28])[0]
    data = np.frombuffer(raw[44:], dtype="<f4").reshape(-1, 4).astype(np.float64)
    return rate, data, int(declared[0]) if declared else 0, res.stdout


def db(x):
    return 20 * np.log10(np.maximum(np.abs(x), 1e-12))


def response(ir, rate, freqs, n=65536):
    spec = np.fft.rfft(ir[:n], n)
    idx = [int(round(f * n / rate)) for f in freqs]
    return spec[idx]


def envelope(x):
    """Amplitud instantánea (señal analítica)."""
    n = len(x)
    spec = np.fft.fft(x)
    h = np.zeros(n)
    h[0] = 1
    h[1:(n + 1) // 2] = 2
    if n % 2 == 0:
        h[n // 2] = 1
    return np.abs(np.fft.ifft(spec * h))


# ---------------------------------------------------------------- 1. Cruces
log("== 1. True Multiband: respuesta de cada banda (48 kHz, cruces por defecto 100 Hz y 500 Hz) ==")
freqs = [25, 50, 100, 200, 400, 500, 1000, 2000, 4000]
for slope_name, slope in (("6", 0.0), ("12", 1 / 3), ("24", 2 / 3), ("48", 1.0)):
    log(f"-- pendiente {slope_name} dB/oct | dB en {freqs} Hz")
    for band, solo in (("suma", 0.0), ("graves", 1 / 3), ("medios", 2 / 3), ("agudos", 1.0)):
        rate, data, lat, _ = run("main=impulse", "sc=silence", "secs=3", OFF, "set:True Multiband=1", f"set:Crossover Slope={slope:.5f}", f"set:Band Solo={solo:.5f}")
        ir = data[int(rate * 0.5):, 2]
        resp = response(ir, rate, freqs)
        extra = ""
        if band == "suma":
            ph = np.degrees(np.angle(resp))
            extra = " | fase (grados): " + " ".join(f"{p:7.1f}" for p in ph)
        if band == "graves":
            extra = f" | pendiente medida 200->400 Hz: {db(resp[4]) - db(resp[3]):.1f} dB/oct"
        if band == "agudos":
            extra = f" | pendiente medida 200->100 Hz: {db(resp[2]) - db(resp[3]):.1f} dB/oct"
        log(f"   {band:7s} " + " ".join(f"{v:7.2f}" for v in db(resp)) + extra)

# ---------------------------------------------------------------- 2. Phase y polaridad
log()
log("== 2. Phase Rotation: módulo y fase frente a la frecuencia ==")
freqs = [30, 60, 120, 500, 2000, 10000]
for name, value in (("90", 0.25), ("180", 0.5), ("270", 0.75)):
    rate, data, _, _ = run("main=impulse", "sc=silence", "secs=3", OFF, f"set:Phase Rotation={value}")
    resp = response(data[int(rate * 0.5):, 2], rate, freqs)
    log(f"Phase {name:>3}: módulo dB " + " ".join(f"{v:6.2f}" for v in db(resp)) + " | fase en grados " + " ".join(f"{p:7.1f}" for p in np.degrees(np.angle(resp))) + f" | en {freqs} Hz")
rate, data, _, _ = run("main=impulse", "sc=silence", "secs=2", OFF, "set:Polarity=1")
log(f"Polarity On: valor del impulso a la salida = {data[int(rate * 0.5), 2]:+.4f}")

# ---------------------------------------------------------------- 3. Mono Maker
log()
log("== 3. Mono Maker a 120 Hz: impulso solo por el canal izquierdo ==")
freqs = [30, 60, 120, 240, 480, 2000]
rate, data, _, _ = run("main=impulse", "sc=silence", "secs=3", "stereo=0", OFF, "set:Mono Maker On=1")
left = response(data[int(rate * 0.5):, 2], rate, freqs)
right = response(data[int(rate * 0.5):, 3], rate, freqs)
log(f"   L dB:      " + " ".join(f"{v:7.2f}" for v in db(left)) + f" | en {freqs} Hz")
log(f"   R dB:      " + " ".join(f"{v:7.2f}" for v in db(right)))
log(f"   L+R dB:    " + " ".join(f"{v:7.2f}" for v in db(left + right)) + "   (0 = sin pérdida de nivel en mono)")
log(f"   lado dB:   " + " ".join(f"{v:7.2f}" for v in db((left - right))) + "   (0 = anchura intacta)")

# ---------------------------------------------------------------- 4. Suavizado frente a frecuencia de muestreo
log()
log("== 4. Suavizado de la ganancia: salto máximo por muestra (forma 1) ==")
for r in (44100, 48000, 96000):
    rate, data, _, _ = run("main=dc", "sc=silence", "secs=3", f"rate={r}")
    step = np.max(np.abs(np.diff(data[rate:, 2] / 0.5)))
    log(f"   {r} Hz: {step:.5f} por muestra -> de 1 a 0 en {1 / step:.1f} muestras = {1000 / step / rate:.3f} ms")

# ---------------------------------------------------------------- 5. Spectra
log()
log("== 5. Spectra: selectividad en régimen estable (Amount 100 %, etapa 1 apagada) ==")
log("   ganancia en dB del tono principal según el tono del sidechain (ambos continuos)")
main_freqs, sc_freqs = [55, 110, 220, 1100, 5000], [50, 100, 200, 1000]
log("   sidechain \\ principal " + " ".join(f"{f:>8d}" for f in main_freqs))
for sf in sc_freqs:
    row = []
    for mf in main_freqs:
        rate, data, lat, _ = run(f"main=tone:{mf}:0.5", f"sc=tone:{sf}:0.5", "secs=3", OFF, "set:Spectra=1", "set:Spectra Amount=1")
        seg = data[2 * rate:int(2.9 * rate), 2]
        row.append(db(np.sqrt(2 * np.mean(seg ** 2)) / 0.5))
    log(f"   {sf:>8d} Hz           " + " ".join(f"{v:8.2f}" for v in row))

log("   profundidad según Amount y nivel del sidechain (principal 55 Hz, sidechain 50 Hz)")
for amount in (0.25, 0.5, 0.75, 1.0):
    row = []
    for level in (0.0001, 0.001, 0.03, 0.25, 0.9):
        rate, data, _, _ = run("main=tone:55:0.5", f"sc=tone:50:{level}", "secs=3", OFF, "set:Spectra=1", f"set:Spectra Amount={amount}")
        seg = data[2 * rate:int(2.9 * rate), 2]
        row.append(db(np.sqrt(2 * np.mean(seg ** 2)) / 0.5))
    log(f"   Amount {int(amount * 100):3d} %: " + " ".join(f"{v:7.2f}" for v in row) + "  dB con sidechain a 0,0001 / 0,001 / 0,03 / 0,25 / 0,9")
rate, data, lat, _ = run("main=tone:55:0.5", "sc=silence", "secs=3", OFF, "set:Spectra=1", "set:Spectra Amount=1")
log(f"   con el sidechain en silencio: {db(np.sqrt(2 * np.mean(data[2 * rate:int(2.9 * rate), 2] ** 2)) / 0.5):.2f} dB")

log("   tiempos con un kick cada 2 s (principal 55 Hz, Amount 100 %)")
rate, data, lat, _ = run("main=tone:55:0.5", "sc=kick", "secs=9", "bpm=30", OFF, "set:Spectra=1", "set:Spectra Amount=1")
env = envelope(data[:, 2]) / 0.5
beat = rate * 2
cyc = env[2 * beat:3 * beat]
low = int(np.argmin(cyc))
half = np.where(cyc[low:] > (1 + cyc[low]) / 2)[0]
ninety = np.where(cyc[low:] > 0.9)[0]
log(f"   mínimo {db(cyc[low]):.1f} dB a los {1000 * low / rate:.1f} ms del golpe | vuelve a media profundidad {1000 * (half[0] if len(half) else -1) / rate:.0f} ms después"
    f" | al 90 % {1000 * (ninety[0] if len(ninety) else -1) / rate:.0f} ms después | ganancia justo antes del golpe {db(cyc[-200]):.2f} dB")
beat = rate // 2
rate, data, lat, _ = run("main=noise", "sc=kick", "secs=6", OFF, "set:Spectra=1", "set:Spectra Amount=1")
bands = [(30, 60), (60, 120), (120, 240), (240, 500), (500, 1000), (1000, 4000), (4000, 16000)]
n = 4096
during, between = [], []
for b in range(3, 11):
    for store, offset in ((during, int(0.01 * rate)), (between, int(0.38 * rate))):
        a = b * beat + offset
        win = np.hanning(n)
        store.append((np.abs(np.fft.rfft(data[a:a + n, 0] * win)) ** 2, np.abs(np.fft.rfft(data[a:a + n, 2] * win)) ** 2))
for label, store in (("durante el kick (10-95 ms)", during), ("entre kicks (380-465 ms)", between)):
    pin = np.mean([s[0] for s in store], axis=0)
    pout = np.mean([s[1] for s in store], axis=0)
    f = np.fft.rfftfreq(n, 1 / rate)
    row = [10 * np.log10(pout[(f >= lo) & (f < hi)].sum() / pin[(f >= lo) & (f < hi)].sum()) for lo, hi in bands]
    log(f"   ruido blanco, {label}: " + " ".join(f"{v:6.2f}" for v in row) + f" dB en {bands} Hz")

# ---------------------------------------------------------------- 6. RingMod
log()
log("== 6. RingMod: ganancia del tono principal (1 kHz) con sidechain senoidal de 50 Hz ==")
for smooth in (0.0, 0.5, 1.0):
    for amount in (0.25, 0.5, 1.0):
        row = []
        for level in (0.0625, 0.125, 0.25, 0.5):
            rate, data, lat, _ = run("main=tone:1000:0.5", f"sc=tone:50:{level}", "secs=3", OFF, "set:RingMod=1", f"set:RingMod Amount={amount}", f"set:RingMod Smooth={smooth}")
            env = envelope(data[:, 2])[2 * rate:int(2.9 * rate)] / 0.5
            row.append(f"{env.min():.2f}/{env.mean():.2f}/{env.max():.2f}")
        log(f"   Smooth {int(smooth * 100):3d} Amount {int(amount * 100):3d}: " + "  ".join(row) + "   (mín/media/máx con sidechain a 0,0625 / 0,125 / 0,25 / 0,5)")
rate, data, lat, _ = run("main=tone:1000:0.5", "sc=tone:50:0.25", "secs=3", OFF, "set:RingMod=1", "set:RingMod Amount=1", "set:RingMod Smooth=0")
seg = data[2 * rate:2 * rate + 48000, 2]
spec = np.abs(np.fft.rfft(seg * np.hanning(len(seg))))
top = np.argsort(spec)[-8:][::-1]
log("   Smooth 0, Amount 100, sidechain 0,25: componentes más fuertes (Hz: dB rel.) " + ", ".join(f"{int(i)}: {db(spec[i] / spec.max()):.0f}" for i in sorted(top)))
log(f"   continua a la salida: {np.mean(seg):+.5f}")

# ---------------------------------------------------------------- 7. Ceiling
log()
log("== 7. Ceiling: curva de transferencia (tono de 1 kHz), distorsión y aliasing ==")
levels = [0.25, 0.5, 0.75, 0.9, 1.0, 1.5, 2.0, 4.0]
for mode in ("Limiter", "Soft Clip", "Hard Clip"):
    peaks, thd = [], []
    for level in levels:
        rate, data, lat, _ = run(f"main=tone:1000:{level}", "sc=silence", "secs=3", OFF, f"txt:Output Ceiling={mode}")
        seg = data[2 * rate:2 * rate + 24000, 2]
        peaks.append(np.max(np.abs(seg)))
        spec = np.abs(np.fft.rfft(seg)) ** 2
        fund = spec[500]
        harm = sum(spec[500 * k] for k in range(2, 25))
        thd.append(100 * np.sqrt(harm / fund))
    log(f"   {mode:9s} pico de salida: " + " ".join(f"{p:5.3f}" for p in peaks) + f" | con entrada {levels}")
    log(f"   {mode:9s} THD %:          " + " ".join(f"{t:5.2f}" for t in thd))
    rate, data, lat, _ = run("main=tone:5000:2.0", "sc=silence", "secs=3", OFF, f"txt:Output Ceiling={mode}")
    seg = data[2 * rate:2 * rate + 24000, 2]
    spec = np.abs(np.fft.rfft(seg)) ** 2
    harmonic = np.zeros(len(spec), bool)
    harmonic[[2500 * k for k in range(1, 5)]] = True
    harmonic[0] = True
    log(f"   {mode:9s} 5 kHz a +6 dB: armónicos {10 * np.log10(spec[harmonic][2:].sum() / spec[2500]):.1f} dB, aliasing (no armónico) {10 * np.log10(max(spec[~harmonic].sum(), 1e-30) / spec[2500]):.1f} dB respecto a la fundamental")
rate, data, lat, _ = run("main=burst:1000", "sc=silence", "secs=3", OFF, "txt:Output Ceiling=Limiter")
env = envelope(data[:, 2])
end = rate + lat                                # fin de la ráfaga fuerte, ya compensado
gain = env[end:end + rate] / 0.25
rec = np.where(gain > 10 ** (-1 / 20))[0]
attack = env[int(0.5 * rate) + lat - 200:int(0.5 * rate) + lat + 2000]
log(f"   Limiter, ráfaga a +6 dB durante 0,5 s: pico máximo {np.max(np.abs(data[:, 2])):.4f} | ganancia al acabar {db(gain[50]):.1f} dB | recupera hasta -1 dB en {1000 * (rec[0] if len(rec) else -1) / rate:.1f} ms"
    f" | sobrepico en el ataque {attack.max():.4f}")

# ---------------------------------------------------------------- 8. Detector
log()
log("== 8. Detector de audio: golpes detectados (16 negras a 120 BPM; forma 7 a 1/8 para poder contar) ==")
expected = {"kick": 16, "kick2": 32, "roll": 56, "kickhat": 16, "soft": 16}
for algo, value in (("Classic", 4 / 6), ("Complex", 5 / 6), ("Dense", 1.0)):
    row = []
    for pattern, want in expected.items():
        rate, data, lat, text = run("main=dc", f"sc={pattern}", "secs=8.2", "set:#0=1", f"set:#2={value:.5f}", f"set:#37={6 / 9:.5f}", "set:#36=1")
        gain = data[:, 2] / 0.5
        hits = int(np.sum((gain[1:] < 0.5) & (gain[:-1] >= 0.5)))
        row.append(f"{pattern} {hits}/{want}")
    name = re.findall(r"SET #2 -> [\d.]+ \((.*?)\)", text)
    log(f"   {algo:8s} (el plugin lo llama «{name[0] if name else '?'}»): " + " | ".join(row))
log("   kick2 = doble golpe a 90 ms; roll = negra, negra, 4 semicorcheas, 8 fusas; kickhat = kick + hats; soft = golpes a 0,9 / 0,45 / 0,22 / 0,11")
for sens in (0.0, 0.25, 0.5, 0.75, 1.0):
    row = []
    for pattern in ("kickhat", "soft"):
        rate, data, lat, _ = run("main=dc", f"sc={pattern}", "secs=8.2", "set:#0=1", f"set:#1={sens}", f"set:#37={6 / 9:.5f}", "set:#36=1")
        gain = data[:, 2] / 0.5
        row.append(f"{pattern} {int(np.sum((gain[1:] < 0.5) & (gain[:-1] >= 0.5)))}/16")
    log(f"   Classic con Sensitivity en {sens:.2f} del recorrido: " + " | ".join(row))
rate, data, lat, _ = run("main=dc", "sc=silence", "secs=4.2", "midi=1", "set:#0=0.5", "set:#36=1")
gain = data[:, 2] / 0.5
log(f"   MIDI con división 1/8 y una nota por negra: {int(np.sum((gain[1:] < 0.5) & (gain[:-1] >= 0.5)))} duckings en 8 negras (8 = un solo ciclo por nota)")

# ---------------------------------------------------------------- 9. Adaptive
log()
log("== 9. Adaptive: bajo senoidal que cambia de nota en cada negra (55 / 65,4 / 73,4 / 82,4 Hz), kick en cada negra ==")
notes = [55.0, 65.41, 73.42, 82.41]
rate, off, _, _ = run("main=notes", "sc=kick", "secs=10")
rate, on, lat, _ = run("main=notes", "sc=kick", "secs=10", "set:Adaptive=1")
beat = rate // 2
log(f"   latencia declarada con Adaptive: {lat} muestras")
for b in range(4, 16):
    a, z = b * beat + int(0.55 * beat), b * beat + int(0.95 * beat)
    f = notes[b % 4]
    t = np.arange(a, z) / rate
    probe_tone = np.exp(-2j * np.pi * f * t)
    c_off = np.sum(off[a:z, 2] * probe_tone)
    c_on = np.sum(on[a + lat:z + lat, 2] * probe_tone)
    shift = np.degrees(np.angle(c_on / c_off))
    log(f"   negra {b:2d} ({f:5.1f} Hz): fase con Adaptive respecto a sin él = {shift:+7.2f} grados (equivale a {-shift / 360 / f * 1000:+.3f} ms) | nivel {db(abs(c_on) / abs(c_off)):+.2f} dB")

open(f"{outdir}/ref_medidas2.txt", "w", encoding="utf-8").write("\n".join(lines))
