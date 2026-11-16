"""Diseño de la red de giro de fase: dos cadenas de pasa-todo de primer orden cuya diferencia de fase es 90 grados.

Los polos se reparten en progresión geométrica entre f_lo y f_hi, alternando entre las dos cadenas.
Imprime el error máximo respecto a 90 grados en la banda útil, a cada frecuencia de muestreo.
"""
import numpy as np


RATE = 48000.0


def poles(n, f_lo, f_hi):
    """Polos en progresión geométrica sobre el eje deformado tan(pi f / fs), que es donde la red es regular."""
    lo, hi = np.tan(np.pi * f_lo / RATE), np.tan(np.pi * f_hi / RATE)
    ratio = (hi / lo) ** (1.0 / (2 * n - 1))
    all_poles = lo * ratio ** np.arange(2 * n)
    return all_poles[0::2], all_poles[1::2]


def chain_phase(pole_tans, f, rate):
    w = np.exp(-2j * np.pi * f / rate)
    h = np.ones_like(w)
    for t in pole_tans:
        c = (t - 1) / (t + 1)
        h *= (c + w) / (1 + c * w)
    return h


for n in (6, 8, 10, 12):
    for f_lo, top in ((0.5, 0.49), (0.7, 0.495), (0.7, 0.498), (1.0, 0.498)):
        row = []
        for rate in (44100, 48000, 96000):
            RATE = float(rate)
            f_hi = top * rate
            a, b = poles(n, f_lo, f_hi)
            for band in ((20, 500), (500, 16000)):
                f = np.geomspace(band[0], band[1], 4000)
                diff = np.degrees(np.angle(chain_phase(b, f, rate) / chain_phase(a, f, rate)))
                row.append(f"{np.max(np.abs((diff + 360) % 360 - 90)):.2f}")
        print(f"n={n} polos de {f_lo} Hz a {top} x fs | error máx. (grados) en 20-500 Hz y 500-16000 Hz a 44,1 / 48 / 96 kHz -> " + " ".join(row))
