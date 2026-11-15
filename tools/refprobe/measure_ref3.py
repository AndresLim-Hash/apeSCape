"""Tercera tanda: recuperación del limitador y naturaleza de la corrección de Adaptive.

Uso: python measure_ref3.py <RefProbe.exe> <plugin.vst3> <carpeta de salida>
"""
import re
import struct
import subprocess
import sys

import numpy as np

probe, plugin, outdir = sys.argv[1], sys.argv[2], sys.argv[3]
lines = []


def log(text=""):
    print(text, flush=True)
    lines.append(text)


def run(*opts):
    wav = f"{outdir}/_tmp.wav"
    res = subprocess.run([probe, plugin, "run", wav, *opts], capture_output=True, text=True, errors="replace")
    declared = re.findall(r"LATENCIA final (-?\d+)", res.stdout)
    raw = open(wav, "rb").read()
    rate = struct.unpack("<I", raw[24:28])[0]
    return rate, np.frombuffer(raw[44:], dtype="<f4").reshape(-1, 4).astype(np.float64), int(declared[0]) if declared else 0


def db(x):
    return 20 * np.log10(np.maximum(np.abs(x), 1e-12))


log("== 10. Limiter: ráfaga de 1 kHz a +6 dB durante 0,5 s y después a -12 dB (pico por ciclo de 1 ms) ==")
rate, data, lat = run("main=burst:1000", "sc=silence", "secs=3", "set:#34=0", "txt:Output Ceiling=Limiter")
out = np.abs(data[:, 2])
cycle = rate // 1000
peaks = out[:len(out) // cycle * cycle].reshape(-1, cycle).max(axis=1)        # un valor por milisegundo
start, end = 500 + round(1000 * lat / rate), 1000 + round(1000 * lat / rate)
log(f"   latencia {lat} muestras | pico en los 10 ms tras empezar la ráfaga: {peaks[start - 1:start + 10].max():.4f} | pico máximo absoluto: {out.max():.4f}")
gain = db(peaks[end + 1:end + 1500] / 0.25)
for target in (-3.0, -1.0, -0.1):
    hit = np.where(gain > target)[0]
    log(f"   tras acabar la ráfaga, la ganancia supera {target} dB a los {int(hit[0]) + 1 if len(hit) else -1} ms")
log("   ganancia (dB) a 1 / 5 / 10 / 20 / 50 / 100 / 200 / 500 ms: " + " ".join(f"{gain[i - 1]:.2f}" for i in (1, 5, 10, 20, 50, 100, 200, 500)))

log()
log("== 11. Adaptive con un bajo con segundo armónico: ¿retardo o giro de fase? ==")
notes = [55.0, 65.41, 73.42, 82.41]
rate, off, _ = run("main=notes2", "sc=kick", "secs=10")
rate, on, lat = run("main=notes2", "sc=kick", "secs=10", "set:Adaptive=1")
beat = rate // 2
n = len(off)
freqs = np.fft.rfftfreq(n, 1 / rate)


def lows(x):
    spec = np.fft.rfft(x)
    spec[freqs > 150] = 0
    return np.fft.irfft(spec, n)


kick = lows(off[:, 1])
sum_off = kick + lows(off[:, 2])
aligned = np.concatenate([on[lat:, 2], np.zeros(lat)])
sum_on = kick + lows(aligned)
gains = []
for b in range(4, 16):
    a, z = b * beat + int(0.55 * beat), b * beat + int(0.95 * beat)
    f = notes[b % 4]
    t = np.arange(a, z) / rate
    shifts = []
    for harmonic in (1, 2):
        tone = np.exp(-2j * np.pi * f * harmonic * t)
        shifts.append(np.degrees(np.angle(np.sum(aligned[a:z] * tone) / np.sum(off[a:z, 2] * tone))))
    as_delay = (shifts[1] - 2 * shifts[0] + 180) % 360 - 180
    as_rotation = (shifts[1] - shifts[0] + 180) % 360 - 180
    wa, wz = b * beat + int(0.10 * beat), b * beat + int(0.50 * beat)
    gain = 10 * np.log10(np.sum(sum_on[wa:wz] ** 2) / np.sum(sum_off[wa:wz] ** 2))
    gains.append(gain)
    log(f"   negra {b:2d} ({f:5.1f} Hz): fundamental {shifts[0]:+7.1f} grados, 2.º armónico {shifts[1]:+7.1f} | error si fuera retardo {as_delay:+6.1f}, si fuera giro {as_rotation:+6.1f}"
        f" | energía de kick+bajo (<150 Hz, 10-50 % del ciclo) {gain:+.2f} dB")
log(f"   energía media de la suma con Adaptive respecto a sin él: {np.mean(gains):+.2f} dB (mín {np.min(gains):+.2f}, máx {np.max(gains):+.2f})")

open(f"{outdir}/ref_medidas3.txt", "w", encoding="utf-8").write("\n".join(lines))
