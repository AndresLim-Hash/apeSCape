"""Compara apeSCape con el referente en las mismas condiciones: disparo por audio, MIDI, latencia y CPU.

Uso: python measure_compare.py <RefProbe.exe> <referente.vst3> <apeSCape.vst3> <carpeta de salida>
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


# Ajustes equivalentes en cada plugin: modo Audio, una forma de recuperación rápida a 1/8 para poder contar golpes.
PLUGINS = {
    "referente": dict(path=ref_plugin, audio=["set:#0=1"], midi=["set:#0=0.5"], fast=["set:#37=0.66667", "set:#36=1"],
                      algos={"Classic": "set:#2=0.66667", "Complex": "set:#2=0.83333", "Dense": "set:#2=1"}),
    "apeSCape": dict(path=ape_plugin, audio=["set:#24=1"], midi=["set:#24=0.5"], fast=[f"set:#4={5 / 12:.5f}", f"set:#2={8 / 14:.5f}"],
                     algos={"Clásico": "set:#27=0", "Complejo": "set:#27=0.5", "Denso": "set:#27=1"}),
}
EXPECTED = {"kick": 16, "kick2": 32, "roll": 56, "kickhat": 16, "soft": 16}


def ducks(gain):
    return int(np.sum((gain[1:] < 0.5) & (gain[:-1] >= 0.5)))


log("== Disparo por audio: golpes detectados sobre los esperados (48 kHz, 16 negras a 120 BPM) ==")
for name, cfg in PLUGINS.items():
    for algo, setting in cfg["algos"].items():
        row = []
        for pattern, want in EXPECTED.items():
            rate, data, lat, _ = run(cfg["path"], "main=dc", f"sc={pattern}", "secs=8.2", *cfg["audio"], *cfg["fast"], setting)
            gain = data[lat + 100:, 2] / 0.5            # se descarta el arranque de la línea de retardo
            row.append(f"{pattern} {ducks(gain)}/{want}")
        log(f"   {name:10s} {algo:9s} " + " | ".join(row))

log()
log("== Disparo por audio: cuándo cruza el ducking el 50 % respecto a la llegada del kick (negativo = antes) ==")
for name, cfg in PLUGINS.items():
    for rate_hz in (44100, 48000, 96000):
        rate, data, lat, _ = run(cfg["path"], "main=dc", "sc=kick", "secs=4.2", f"rate={rate_hz}", *cfg["audio"])
        gain = data[:, 2] / 0.5
        beat = rate // 2
        leads = []
        for k in range(2, 8):
            arrival = k * beat + lat
            seg = gain[arrival - beat // 8:arrival + beat // 8]
            below = np.where(seg < 0.5)[0]
            leads.append(1000 * (below[0] - beat // 8) / rate if len(below) else float("nan"))
        log(f"   {name:10s} {rate_hz} Hz: latencia {lat} muestras ({1000 * lat / rate:.2f} ms) | cruce del 50 %: {np.mean(leads):+.2f} ms (entre {np.min(leads):+.2f} y {np.max(leads):+.2f})")

log()
log("== Disparo MIDI: muestras desde la nota hasta cruzar el 50 %, y latencia ==")
for name, cfg in PLUGINS.items():
    rate, data, lat, _ = run(cfg["path"], "main=dc", "sc=silence", "secs=3.2", "midi=1", *cfg["midi"])
    gain = data[:, 2] / 0.5
    beat = rate // 2
    below = np.where(gain[2 * beat - 50:2 * beat + beat // 2] < 0.5)[0]
    log(f"   {name:10s} latencia {lat} | cruza el 50 % a las {int(below[0]) - 50 if len(below) else -1} muestras de la nota ({1000 * (below[0] - 50) / rate:.2f} ms)")

log()
log("== CPU: % de tiempo real, 1 instancia, 1 hilo, i9-11980HK, entrada con armónicos y kick en el sidechain ==")
log("   (el referente tiene todos sus módulos compilados; apeSCape solo las cuatro etapas y el disparo: no es una comparación de producto)")
for label, mode_key in (("Sync, etapa 1", None), ("Audio, etapa 1", "audio")):
    for rate_hz, block in ((48000, 256), (96000, 32)):
        row = []
        for name, cfg in PLUGINS.items():
            best = min(run(cfg["path"], "main=saw55", "sc=kick", "secs=10", f"rate={rate_hz}", f"block={block}", *(cfg[mode_key] if mode_key else []))[3] for _ in range(3))
            row.append(f"{name} {best:.3f} %")
        log(f"   {label:15s} {rate_hz} Hz / bloque {block:3d}: " + " | ".join(row))

open(f"{outdir}/comparativa_fase6.txt", "w", encoding="utf-8").write("\n".join(lines))
