// Señales de prueba reproducibles, las mismas que usa tools/refprobe para medir el referente.
#pragma once

#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

namespace testsignals
{
constexpr double twoPi = 6.283185307179586;

inline float kickSample (double t, double decay)
{
    const double f0 = 50.0, f1 = 160.0, tau = 0.03;
    return (float) (std::sin (twoPi * (f0 * t + (f1 - f0) * tau * (1.0 - std::exp (-t / tau)))) * std::exp (-t / decay));
}

struct Pattern
{
    std::vector<float> audio;
    std::vector<int> onsets;      // muestra en la que empieza cada golpe que debe detectarse
};

inline void addKick (Pattern& p, double rate, double at, float amp, double decay = 0.18)
{
    const int start = (int) std::lround (at * rate);
    if (start >= (int) p.audio.size())
        return;
    p.onsets.push_back (start);
    const int length = (int) (decay * 6.0 * rate);
    for (int i = 0; i < length && start + i < (int) p.audio.size(); ++i)
        p.audio[(size_t) (start + i)] += amp * kickSample ((double) i / rate, decay);
}

/** kick, kick2 (doble golpe a 90 ms), roll (negra, negra, 4 semicorcheas, 8 fusas), kickhat (kick + hats), soft (cada vez más flojo). */
inline Pattern make (const std::string& kind, double rate, double seconds, double bpm = 120.0)
{
    Pattern p;
    p.audio.assign ((size_t) (seconds * rate), 0.0f);
    const double beat = 60.0 / bpm;
    const int beats = (int) (seconds / beat);
    uint32_t seed = 23;
    const auto noise = [&seed] { seed = seed * 1664525u + 1013904223u; return (float) (seed >> 8) / 8388608.0f - 1.0f; };

    for (int b = 0; b < beats; ++b)
    {
        const double at = b * beat;
        if (kind == "kick") addKick (p, rate, at, 0.9f);
        else if (kind == "kick2") { addKick (p, rate, at, 0.9f, 0.06); addKick (p, rate, at + 0.09, 0.75f, 0.06); }
        else if (kind == "soft") addKick (p, rate, at, 0.9f * (float) std::pow (0.5, b % 4));
        else if (kind == "roll")
        {
            const int hits = (b % 4 < 2) ? 1 : (b % 4 == 2 ? 4 : 8);
            for (int h = 0; h < hits; ++h)
                addKick (p, rate, at + beat * h / hits, 0.9f, hits == 1 ? 0.18 : 0.025);
        }
        else if (kind == "kickhat")
        {
            addKick (p, rate, at, 0.9f);
            for (int h = 1; h < 4; ++h)
            {
                const int start = (int) ((at + beat * h / 4.0) * rate);
                float previous = 0.0f;
                for (int i = 0; i < (int) (0.05 * rate) && start + i < (int) p.audio.size(); ++i)
                {
                    const float n = noise();
                    p.audio[(size_t) (start + i)] += 0.35f * (n - previous) * (float) std::exp (-(double) i / (0.012 * rate));
                    previous = n;
                }
            }
        }
    }
    return p;
}
}
