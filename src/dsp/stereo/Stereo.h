// Mono Maker y anchura estéreo. Trabaja en Mid/Side: Mid = (L + R) / 2, Side = (L - R) / 2.
//
// El Mono Maker quita los graves del canal Side con un paso alto; el Mid no se toca. Por eso la suma a mono (L + R)
// es exactamente la misma que a la entrada con cualquier pendiente: no hay pérdida de energía ni cancelación.
// La anchura escala el Side que queda por encima del corte. Sin latencia.
#pragma once

#include "../core/Biquad.h"

namespace ape
{
struct StereoParams
{
    bool monoMaker = false;
    float monoHz = 120.0f;       // 20..300
    int monoSlope = 0;           // 0 = 6 dB/oct, 1 = 12 dB/oct, 2 = 24 dB/oct
    float width = 1.0f;          // 0 = mono, 1 = sin cambio, 2 = doble de Side
};

class StereoProcessor
{
public:
    void prepare (double newSampleRate) noexcept
    {
        sampleRate = newSampleRate;
        for (auto& f : filters)
            f.reset();
        currentHz = -1.0f;
        currentSlope = -1;
        width = 1.0f;
        monoMix = 0.0f;
        slew = (float) (1.0 / (0.005 * sampleRate));
    }

    /** Una vez por bloque. */
    void setParams (const StereoParams& p) noexcept
    {
        target = p;
        if (p.monoMaker && (p.monoHz != currentHz || p.monoSlope != currentSlope))
        {
            if (p.monoSlope != currentSlope)
                for (auto& f : filters)
                    f.reset();
            currentHz = p.monoHz;
            currentSlope = p.monoSlope;
            if (p.monoSlope == 0)
                filters[0].setHighPass1 (sampleRate, p.monoHz);
            else
                for (auto& f : filters)
                    f.setHighPass2 (sampleRate, p.monoHz);
        }
    }

    bool isNeutral() const noexcept { return ! target.monoMaker && target.width == 1.0f && monoMix == 0.0f && width == 1.0f; }

    void process (float& left, float& right) noexcept
    {
        // Encender y apagar se funde en 5 ms para no hacer clic.
        monoMix = std::clamp (monoMix + (target.monoMaker ? slew : -slew), 0.0f, 1.0f);
        width += std::clamp (target.width - width, -slew, slew);

        const double mid = 0.5 * ((double) left + right);
        double side = 0.5 * ((double) left - right);
        if (monoMix > 0.0f)
        {
            double filtered = filters[0].process (side);
            if (currentSlope == 2)
                filtered = filters[1].process (filtered);
            side += (double) monoMix * (filtered - side);
        }
        side *= width;
        left = (float) (mid + side);
        right = (float) (mid - side);
    }

private:
    double sampleRate = 48000.0;
    StereoParams target;
    Biquad filters[2];
    float currentHz = -1.0f, width = 1.0f, monoMix = 0.0f, slew = 1.0f;
    int currentSlope = -1;
};
}
