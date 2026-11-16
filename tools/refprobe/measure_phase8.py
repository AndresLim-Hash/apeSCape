"""Compara la etapa de salida de apeSCape con el referente: Ceiling (tres modos) y Mono Maker.

Uso: python measure_phase8.py <RefProbe.exe> <referente.vst3> <apeSCape.vst3> <carpeta de salida>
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


REF_OFF, APE_OFF = ["set:#34=0"], ["set:#0=0"]
CONFIGS = {
    "Limitador": (["txt:Output Ceiling=Limiter"], ["set:#66=0.33333"]),
    "Clip suave": (["txt:Output Ceiling=Soft Clip"], ["set:#66=0.66667"]),
    "Clip duro": (["txt:Output Ceiling=Hard Clip"], ["set:#66=1"]),
    "Clip suave x4": (None, ["set:#66=0.66667", "set:#71=1"]),
    "Clip duro x4": (None, ["set:#66=1", "set:#71=1"]),
}

log("== Ceiling a 48 kHz: tono de 1 kHz a +6 dB (pico y distorsión) y de 5 kHz a +6 dB (aliasing = energía no armónica) ==")
for name, (ref_opts, ape_opts) in CONFIGS.items():
    for plugin_name, path, off, opts in (("referente", ref_plugin, REF_OFF, ref_opts), ("apeSCape", ape_plugin, APE_OFF, ape_opts)):
        if opts is None:
            continue
        rate, data, lat, _ = run(path, "main=tone:1000:2.0", "sc=silence", "secs=3", *off, *opts)
        seg = data[2 * rate:2 * rate + 24000, 2]
        spec = np.abs(np.fft.rfft(seg)) ** 2
        thd = 100 * np.sqrt(sum(spec[500 * k] for k in range(2, 25)) / spec[500])
        rate, data, _, cpu = run(path, "main=tone:5000:2.0", "sc=silence", "secs=3", *off, *opts)
        seg5 = data[2 * rate:2 * rate + 24000, 2]
        spec5 = np.abs(np.fft.rfft(seg5)) ** 2
        harmonic = np.zeros(len(spec5), bool)
        harmonic[[0] + [2500 * k for k in range(1, 5)]] = True
        alias = 10 * np.log10(max(spec5[~harmonic].sum(), 1e-30) / spec5[2500])
        log(f"   {name:14s} {plugin_name:10s} latencia {lat:4d} muestras ({1000 * lat / rate:5.2f} ms) | pico {np.max(np.abs(seg)):.4f} | THD {thd:6.2f} % | aliasing {alias:7.1f} dB | CPU {cpu:.3f} %")

log()
log("== Limitador: ráfaga de 1 kHz a +6 dB durante 0,5 s y luego a -12 dB ==")
for plugin_name, path, off, opts in (("referente", ref_plugin, REF_OFF, CONFIGS["Limitador"][0]), ("apeSCape", ape_plugin, APE_OFF, CONFIGS["Limitador"][1])):
    rate, data, lat, _ = run(path, "main=burst:1000", "sc=silence", "secs=3", *off, *opts)
    out = np.abs(data[:, 2])
    cycle = rate // 1000
    peaks = out[:len(out) // cycle * cycle].reshape(-1, cycle).max(axis=1)
    end = 1000 + round(1000 * lat / rate)
    gain = db(peaks[end + 1:end + 1500] / 0.25)
    times = [int(np.where(gain > t)[0][0]) + 1 if np.any(gain > t) else -1 for t in (-3.0, -1.0, -0.1)]
    log(f"   {plugin_name:10s} pico máximo {out.max():.4f} | recupera -3 dB en {times[0]} ms, -1 dB en {times[1]} ms, -0,1 dB en {times[2]} ms")

log()
log("== Mono Maker a 120 Hz, impulso solo por la izquierda: nivel de L+R y del Side (L-R), en dB ==")
freqs = [30, 60, 120, 240, 480, 2000]
for plugin_name, path, off, opts in (("referente 6 dB", ref_plugin, REF_OFF, ["set:Mono Maker On=1"]), ("apeSCape 6 dB", ape_plugin, APE_OFF, ["set:#62=1"]),
                                     ("apeSCape 12 dB", ape_plugin, APE_OFF, ["set:#62=1", "set:#64=0.5"]), ("apeSCape 24 dB", ape_plugin, APE_OFF, ["set:#62=1", "set:#64=1"])):
    rate, data, lat, _ = run(path, "main=impulse", "sc=silence", "secs=3", "stereo=0", *off, *opts)
    n = 65536
    left = np.fft.rfft(data[rate // 2:, 2][:n], n)
    right = np.fft.rfft(data[rate // 2:, 3][:n], n)
    idx = [int(round(f * n / rate)) for f in freqs]
    log(f"   {plugin_name:15s} L+R " + " ".join(f"{v:6.2f}" for v in db((left + right)[idx])) + " | Side " + " ".join(f"{v:7.2f}" for v in db((left - right)[idx])) + f" | en {freqs} Hz")

open(f"{outdir}/comparativa_fase8.txt", "w", encoding="utf-8").write("\n".join(lines))
