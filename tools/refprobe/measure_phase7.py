"""Compara los módulos de la Fase 7 de apeSCape con el referente: latencia, CPU, Spectra, RingMod y Adaptive.

Uso: python measure_phase7.py <RefProbe.exe> <referente.vst3> <apeSCape.vst3> <carpeta de salida>
"""
import re
import struct
import subprocess
import sys

import numpy as np

probe, ref_plugin, ape_plugin, outdir = sys.argv[1:5]
lines = []


def log(text=""):
    print(text, flush=True)
    lines.append(text)


def run(plugin, *opts):
    wav = f"{outdir}/_tmp.wav"
    res = subprocess.run([probe, plugin, "run", wav, *opts], capture_output=True, text=True, errors="replace")
    latency = int(re.findall(r"LATENCIA final (-?\d+)", res.stdout)[0])
    cpu = float(re.findall(r"CPU ([\d.]+) %", res.stdout)[0])
    raw = open(wav, "rb").read()
    rate = struct.unpack("<I", raw[24:28])[0]
    return rate, np.frombuffer(raw[44:], dtype="<f4").reshape(-1, 4).astype(np.float64), latency, cpu


def db(x):
    return 20 * np.log10(np.maximum(np.abs(x), 1e-12))


def level(x):
    return np.sqrt(2 * np.mean(x ** 2))


# Los mismos ajustes en cada plugin. En apeSCape: 34 = Etapa... ver `RefProbe info`; los índices son los de su lista de parámetros.
REF = dict(path=ref_plugin, stage_off=["set:#34=0"], configs={
    "todo apagado (solo etapa 1)": [],
    "True Multiband 24 dB": ["set:True Multiband=1"],
    "Phase 90": ["set:Phase Rotation=0.25"],
    "Spectra": ["set:Spectra=1", "set:Spectra Amount=1"],
    "RingMod": ["set:RingMod=1", "set:RingMod Amount=1"],
    "Adaptive": ["set:Adaptive=1"],
})
APE = dict(path=ape_plugin, stage_off=["set:#0=0"], configs={
    "todo apagado (solo etapa 1)": [],
    "True Multiband 24 dB": ["set:#54=1"],
    "Phase 90": ["set:#39=0.25"],
    "Spectra": ["set:#42=0.66667", "set:#44=1"],
    "RingMod": ["set:#42=1", "set:#51=1"],
    "Adaptive": ["set:#42=0.33333"],
})
PLUGINS = {"referente": REF, "apeSCape": APE}

log("== Latencia declarada (48 kHz) y CPU (% de tiempo real, 1 instancia, 1 hilo, i9-11980HK, 48 kHz / bloque 256, mejor de 3) ==")
for config in REF["configs"]:
    row = []
    for name, cfg in PLUGINS.items():
        results = [run(cfg["path"], "main=saw55", "sc=kick", "secs=10", *cfg["configs"][config]) for _ in range(3)]
        row.append(f"{name}: {results[0][2]:5d} muestras ({1000 * results[0][2] / 48000:6.2f} ms), CPU {min(r[3] for r in results):.3f} %")
    log(f"   {config:28s} | " + " | ".join(row))

log()
log("== Spectra al 100 %: ganancia (dB) del bajo según su frecuencia, con el sidechain en 50 Hz continuo ==")
for name, cfg in PLUGINS.items():
    row = []
    for f in (55, 110, 220, 1100):
        rate, data, lat, _ = run(cfg["path"], f"main=tone:{f}:0.5", "sc=tone:50:0.5", "secs=3", *cfg["stage_off"], *cfg["configs"]["Spectra"])
        row.append(f"{f} Hz {db(level(data[2 * rate:int(2.9 * rate), 2]) / 0.5):6.2f}")
    log(f"   {name:10s} " + " | ".join(row))

log("== Spectra: recuperación tras un kick aislado (bajo de 55 Hz, un kick cada 2 s) ==")
for name, cfg in PLUGINS.items():
    rate, data, lat, _ = run(cfg["path"], "main=tone:55:0.5", "sc=kick", "secs=9", "bpm=30", *cfg["stage_off"], *cfg["configs"]["Spectra"])
    cycle = int(round(rate / 55))
    out = np.abs(data[4 * rate + lat:6 * rate + lat, 2])
    peaks = db(out[:len(out) // cycle * cycle].reshape(-1, cycle).max(axis=1) / 0.5)
    lowest = int(np.argmin(peaks))
    back = np.where(peaks[lowest:] > -1.0)[0]
    log(f"   {name:10s} corte máximo {peaks[lowest]:6.1f} dB a los {1000 * lowest * cycle / rate:4.0f} ms | de vuelta a -1 dB a los {1000 * (lowest + (back[0] if len(back) else 0)) * cycle / rate:5.0f} ms del golpe")

log()
log("== RingMod al 100 %, Suave 0: tono de 1 kHz con sidechain de 50 Hz a 0,25 ==")
for name, cfg in PLUGINS.items():
    rate, data, lat, _ = run(cfg["path"], "main=tone:1000:0.5", "sc=tone:50:0.25", "secs=3", *cfg["stage_off"], *cfg["configs"]["RingMod"])
    seg = data[2 * rate:2 * rate + 48000, 2]
    cycle = rate // 1000
    peaks = np.abs(seg).reshape(-1, cycle).max(axis=1) / 0.5
    spec = np.abs(np.fft.rfft(seg * np.hanning(len(seg))))
    wanted = np.zeros(len(spec), bool)
    for k in range(-20, 21):
        wanted[max(0, 1000 + 100 * k - 3):1000 + 100 * k + 4] = True         # el tono y sus bandas laterales cada 100 Hz
    alias = 10 * np.log10(max((spec[~wanted] ** 2).sum(), 1e-30) / (spec ** 2).sum())
    log(f"   {name:10s} latencia {lat:4d} muestras | ganancia mín {peaks.min():.2f}, máx {peaks.max():.2f} | energía fuera del tono y de sus bandas laterales: {alias:6.1f} dB | continua {np.mean(seg):+.5f}")

log()
log("== Adaptive: kick con cola en 55 Hz y bajo de 55 Hz que entra con fase distinta en cada negra ==")
log("   energía de kick + bajo del 10 al 50 % de cada negra, con Adaptive respecto a sin él (positivo = se suman mejor)")
for name, cfg in PLUGINS.items():
    rate, off, _, _ = run(cfg["path"], "main=phase55", "sc=tonal55", "secs=10")
    rate, on, lat, _ = run(cfg["path"], "main=phase55", "sc=tonal55", "secs=10", *cfg["configs"]["Adaptive"])
    beat = rate // 2
    gains = []
    for b in range(4, 18):
        a, z = b * beat + beat // 10, b * beat + beat // 2
        gains.append(10 * np.log10(np.sum((off[a:z, 1] + on[a + lat:z + lat, 2]) ** 2) / np.sum((off[a:z, 1] + off[a:z, 2]) ** 2)))
    log(f"   {name:10s} latencia {lat:5d} muestras ({1000 * lat / rate:.0f} ms) | media {np.mean(gains):+.2f} dB | peor golpe {np.min(gains):+.2f} dB | mejor {np.max(gains):+.2f} dB")

open(f"{outdir}/comparativa_fase7.txt", "w", encoding="utf-8").write("\n".join(lines))
