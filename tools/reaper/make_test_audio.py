# Crea el audio de prueba para tools/reaper/host_check.lua: un bajo y un kick a 120 BPM, 6 s, 48 kHz, 16 bits.
# Uso: python make_test_audio.py <carpeta>
import math
import struct
import sys
import wave

RATE = 48000
SECONDS = 6


def write(path, samples):
    with wave.open(path, "wb") as f:
        f.setnchannels(2)
        f.setsampwidth(2)
        f.setframerate(RATE)
        data = bytearray()
        for value in samples:
            v = max(-32767, min(32767, int(round(value * 32767))))
            data += struct.pack("<hh", v, v)
        f.writeframes(bytes(data))


def bass(i):
    t = i / RATE
    return 0.45 * math.sin(2 * math.pi * 55 * t) + 0.2 * math.sin(2 * math.pi * 110 * t) + 0.08 * math.sin(2 * math.pi * 880 * t)


def kick(i):
    t = (i % (RATE // 2)) / RATE          # un golpe cada negra a 120 BPM
    phase = 2 * math.pi * (45 * t + (160 - 45) * 0.03 * (1 - math.exp(-t / 0.03)))
    return 0.9 * math.sin(phase) * math.exp(-t / 0.12)


folder = sys.argv[1]
total = RATE * SECONDS
write(folder + "/bass.wav", [bass(i) for i in range(total)])
write(folder + "/kick.wav", [kick(i) for i in range(total)])
print("ok")
