# Compara los renders de tools/reaper/host_check.lua.
# Uso: python compare_renders.py <carpeta>
import math
import sys
import wave


def read(path):
    with wave.open(path, "rb") as f:
        width, channels, frames = f.getsampwidth(), f.getnchannels(), f.getnframes()
        raw = f.readframes(frames)
    scale = float(1 << (8 * width - 1))
    left = []
    step = width * channels
    for i in range(0, len(raw), step):
        left.append(int.from_bytes(raw[i:i + width], "little", signed=True) / scale)
    return left


def db(x):
    return "%.1f dB" % (20 * math.log10(max(x, 1e-12)))


def compare(folder, a, b):
    x, y = read(folder + "/" + a), read(folder + "/" + b)
    n = min(len(x), len(y))
    worst = max(abs(x[i] - y[i]) for i in range(n))
    peak = max(abs(v) for v in x[:n])
    print("%s frente a %s: diferencia maxima %s (pico de la senal %s, %d muestras)" % (a, b, db(worst), db(peak), n))
    return x


folder = sys.argv[1]
wet = compare(folder, "wet_vst3.wav", "wet_clap.wav")
compare(folder, "dry_vst3.wav", "sin_plugin.wav")
compare(folder, "dry_clap.wav", "sin_plugin.wav")
dry = compare(folder, "wet_vst3.wav", "sin_plugin.wav")

# Donde cae el ducking respecto a cada golpe (uno cada 24000 muestras): nivel RMS en ventanas de 10 ms.
window = 480
for start in (-960, -480, 0, 480, 2400, 7200, 16800):
    values = []
    for beat in range(2, 10):
        at = beat * 24000 + start
        values.append(math.sqrt(sum(v * v for v in wet[at:at + window]) / window))
    print("ventana a %+5.0f ms del golpe: %s" % (start / 48.0, db(sum(values) / len(values))))
