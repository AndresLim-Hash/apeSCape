"""Mide el comportamiento observable de un plugin de sidechain con RefProbe.

Uso: python measure_ref.py <RefProbe.exe> <plugin.vst3> <carpeta de salida>
Escribe un informe de texto con la latencia declarada y medida por modo, y las curvas de ganancia.
"""
import re
import struct
import subprocess
import sys

import numpy as np

probe, plugin, outdir = sys.argv[1], sys.argv[2], sys.argv[3]


def run(tag, *opts):
    wav = f"{outdir}/{tag}.wav"
    res = subprocess.run([probe, plugin, "run", wav, *opts], capture_output=True, text=True, errors="replace")
    declared = [int(x) for x in re.findall(r"LATENCIA final (-?\d+)", res.stdout)]
    with open(wav, "rb") as f:
        raw = f.read()
    rate = struct.unpack("<I", raw[24:28])[0]
    data = np.frombuffer(raw[44:], dtype="<f4").reshape(-1, 4)
    return rate, data, (declared[0] if declared else None), res.stdout


def impulse_delay(data, rate):
    """Retardo del impulso de la entrada principal en la salida (muestras), y su pico."""
    start = int(rate * 0.5)
    out = data[:, 2]
    peak = int(np.argmax(np.abs(out)))
    return peak - start, float(out[peak])


lines = []


def log(text=""):
    print(text)
    lines.append(text)


STAGE1_OFF = "set:#34=0"

log("== 1. Latencia por modo (48 kHz, bloque 256; impulso en la entrada, etapa 1 apagada) ==")
cases = [
    ("base_sync", []),
    ("modo_midi", ["set:#0=0.5"]),
    ("modo_audio", ["set:#0=1"]),
    ("ceiling_limiter", ["txt:Output Ceiling=Limiter"]),
    ("ceiling_soft", ["txt:Output Ceiling=Soft Clip"]),
    ("ceiling_hard", ["txt:Output Ceiling=Hard Clip"]),
    ("ringmod", ["set:RingMod=1"]),
    ("spectra", ["set:Spectra=1"]),
    ("adaptive", ["set:Adaptive=1"]),
    ("true_multiband_24", ["set:True Multiband=1"]),
    ("true_multiband_48", ["set:True Multiband=1", "set:Crossover Slope=1"]),
    ("true_multiband_6", ["set:True Multiband=1", "set:Crossover Slope=0"]),
    ("mono_maker", ["set:Mono Maker On=1"]),
    ("align_delay_10ms", ["set:Align Delay=0.5"]),
    ("phase_90", ["set:Phase Rotation=0.25"]),
]
for tag, opts in cases:
    rate, data, declared, _ = run("lat_" + tag, "main=impulse", "sc=silence", "secs=2", STAGE1_OFF, *opts)
    delay, peak = impulse_delay(data, rate)
    energy = float(np.sum(data[:, 2] ** 2))
    log(f"{tag:22s} declarada={declared!s:>6} muestras ({1000 * (declared or 0) / rate:7.3f} ms) | pico de salida en +{delay} muestras "
        f"({1000 * delay / rate:7.3f} ms) valor={peak:+.4f} energia={energy:.4f}")

log()
log("== 2. Latencia frente a frecuencia de muestreo (modo Audio; Ceiling Limiter; Adaptive; RingMod) ==")
for rate_hz in (44100, 48000, 88200, 96000):
    row = []
    for tag, opts in (("audio", ["set:#0=1"]), ("limiter", ["txt:Output Ceiling=Limiter"]), ("adaptive", ["set:Adaptive=1"]), ("ringmod", ["set:RingMod=1"])):
        rate, data, declared, _ = run(f"sr_{tag}_{rate_hz}", "main=impulse", "sc=silence", "secs=2", f"rate={rate_hz}", STAGE1_OFF, *opts)
        delay, _ = impulse_delay(data, rate)
        row.append(f"{tag}: decl={declared} med={delay} ({1000 * delay / rate:.3f} ms)")
    log(f"{rate_hz:6d} Hz | " + " | ".join(row))

log()
log("== 3. Curvas de ganancia de las 10 formas (Sync 1/4, 120 BPM, entrada continua 0,5; ganancia = salida / 0,5) ==")
for shape in range(10):
    rate, data, declared, _ = run(f"shape_{shape + 1}", "main=dc", "sc=silence", "secs=3", f"set:#37={shape / 9:.6f}")
    beat = int(rate * 0.5)
    cycle = data[2 * beat:3 * beat, 2] / 0.5          # tercer ciclo, ya estable
    marks = [0, 0.02, 0.05, 0.1, 0.15, 0.2, 0.3, 0.4, 0.5, 0.6, 0.7, 0.8, 0.9, 0.98]
    values = " ".join(f"{cycle[int(m * (beat - 1))]:.3f}" for m in marks)
    step = float(np.max(np.abs(np.diff(cycle))))
    wrap = float(abs(data[3 * beat, 2] - data[3 * beat - 1, 2]) / 0.5)
    log(f"forma {shape + 1:2d}: min={cycle.min():.4f} max={cycle.max():.4f} salto max/muestra={step:.5f} salto en el cierre de ciclo={wrap:.5f}")
    log(f"          ganancia en {marks} del ciclo:")
    log(f"          {values}")

log()
log("== 4. Mix, Tension y Position sobre la forma 1 ==")
for tag, opts in (("mix50", ["set:#35=0.5"]), ("tension0", ["set:#38=0"]), ("tension100", ["set:#38=1"]), ("pos-0.75", ["set:#39=0"]), ("pos+0.75", ["set:#39=1"])):
    rate, data, _, _ = run("s1_" + tag, "main=dc", "sc=silence", "secs=3", *opts)
    beat = int(rate * 0.5)
    cycle = data[2 * beat:3 * beat, 2] / 0.5
    marks = [0, 0.05, 0.1, 0.2, 0.3, 0.5, 0.7, 0.9]
    log(f"{tag:11s} min={cycle.min():.4f} en {np.argmin(cycle) / beat:.3f} del ciclo | " + " ".join(f"{cycle[int(m * (beat - 1))]:.3f}" for m in marks))

log()
log("== 5. Transporte detenido y cambio de tamaño de bloque (forma 1) ==")
for block in (32, 64, 128, 256, 512, 1024):
    rate, data, _, _ = run(f"blk_{block}", "main=dc", "sc=silence", "secs=3", f"block={block}")
    beat = int(rate * 0.5)
    cycle = data[2 * beat:3 * beat, 2] / 0.5
    log(f"bloque {block:5d}: min={cycle.min():.5f} en la muestra {int(np.argmin(cycle))} | ganancia al 10 % del ciclo={cycle[int(0.1 * beat)]:.5f}")

log()
log("== 6. Disparo por audio (kick sintético en cada negra, entrada continua 0,5) ==")
for algo, value in (("Classic", 0.6667), ("Complex", 0.8333), ("Dense", 1.0)):
    rate, data, declared, _ = run(f"audio_{algo}", "main=dc", "sc=kick", "secs=4", "set:#0=1", f"set:#2={value}")
    beat = int(rate * 0.5)
    lat = declared or 0
    out = data[:, 2] / 0.5
    starts = []
    for k in range(2, 7):
        seg = out[k * beat - beat // 4:k * beat + beat // 2]
        below = np.where(seg < 0.5)[0]
        starts.append(int(below[0]) - beat // 4 if len(below) else None)
    log(f"{algo:8s} declarada={declared} | primera muestra con ganancia < 0,5 respecto al inicio del kick (sin compensar): {starts} "
        f"| compensada: {[None if s is None else s - lat for s in starts]} | ganancia minima={out[2 * beat:].min():.4f}")

log()
log("== 7. Disparo MIDI (nota en cada negra) ==")
rate, data, declared, _ = run("midi_trigger", "main=dc", "sc=silence", "secs=3", "midi=1", "set:#0=0.5")
beat = int(rate * 0.5)
out = data[:, 2] / 0.5
below = np.where(out[2 * beat - 100:2 * beat + beat // 2] < 0.5)[0]
log(f"declarada={declared} | primera muestra con ganancia < 0,5 respecto a la nota: {int(below[0]) - 100 if len(below) else None} | min={out[beat:].min():.4f}")

open(f"{outdir}/ref_medidas.txt", "w", encoding="utf-8").write("\n".join(lines))
