// Sección de filtro de segundo orden con estado en doble precisión (forma directa II traspuesta).
// Las de primer orden usan la misma sección con b2 = a2 = 0.
#pragma once

#include <algorithm>
#include <cmath>

namespace ape
{
constexpr double pi = 3.14159265358979323846;

struct Biquad
{
    double b0 = 1.0, b1 = 0.0, b2 = 0.0, a1 = 0.0, a2 = 0.0, z1 = 0.0, z2 = 0.0;

    void reset() noexcept { z1 = z2 = 0.0; }

    double process (double x) noexcept
    {
        const double y = b0 * x + z1;
        z1 = b1 * x - a1 * y + z2;
        z2 = b2 * x - a2 * y;
        return y;
    }

    void setLowPass1 (double sampleRate, double hz) noexcept
    {
        const double k = std::tan (pi * clampHz (sampleRate, hz) / sampleRate);
        b0 = b1 = k / (1.0 + k);
        b2 = 0.0;
        a1 = (k - 1.0) / (k + 1.0);
        a2 = 0.0;
    }

    void setHighPass1 (double sampleRate, double hz) noexcept
    {
        const double k = std::tan (pi * clampHz (sampleRate, hz) / sampleRate);
        b0 = 1.0 / (1.0 + k);
        b1 = -b0;
        b2 = 0.0;
        a1 = (k - 1.0) / (k + 1.0);
        a2 = 0.0;
    }

    void setLowPass2 (double sampleRate, double hz, double q = 0.70710678118654752) noexcept { set2 (sampleRate, hz, q, false); }
    void setHighPass2 (double sampleRate, double hz, double q = 0.70710678118654752) noexcept { set2 (sampleRate, hz, q, true); }

private:
    static double clampHz (double sampleRate, double hz) noexcept { return std::clamp (hz, 1.0, sampleRate * 0.49); }

    void set2 (double sampleRate, double hz, double q, bool highPass) noexcept
    {
        const double w = 2.0 * pi * clampHz (sampleRate, hz) / sampleRate;
        const double cosw = std::cos (w), alpha = std::sin (w) / (2.0 * q), a0 = 1.0 + alpha;
        b1 = (highPass ? -(1.0 + cosw) : (1.0 - cosw)) / a0;
        b0 = b2 = std::abs (b1) * 0.5;
        a1 = -2.0 * cosw / a0;
        a2 = (1.0 - alpha) / a0;
    }
};
}
