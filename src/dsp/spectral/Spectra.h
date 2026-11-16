// Spectra: el bajo pierde nivel solo en las frecuencias que ocupa el kick. Sin latencia.
//
// Es un ecualizador dinámico: 16 filtros de campana en serie sobre el bajo, a media octava uno de otro (30 Hz a 5,4 kHz).
// La profundidad de cada campana sigue la energía del kick en esa misma banda. Con todas las campanas a 0 dB el bajo
// pasa intacto, así que no hay coloración cuando el kick calla.
//
// La profundidad depende de la forma del espectro del kick, no de su volumen (la banda más fuerte recibe el corte
// máximo), y además sigue la caída del propio golpe: cuando el kick ha bajado `depthRangeDb` desde su pico, el corte
// ha desaparecido. Así el bajo recupera con el kick en lugar de quedarse hundido.
#pragma once

#include "../core/Biquad.h"

#include <array>

namespace ape
{
struct SpectraParams
{
    float amount = 0.5f;          // 0..1
    float maxCutDb = 24.0f;       // corte de la banda más fuerte con amount = 1
    float releaseMs = 120.0f;     // tiempo de recuperación de cada banda
    float thresholdDb = -50.0f;   // un kick por debajo de este nivel no actúa
    float focusHz = 20000.0f;     // por encima de esta frecuencia no se corta
    float smooth = 0.3f;          // 0..1: reparte el corte entre bandas vecinas
};

class Spectra
{
public:
    static constexpr int numBands = 16;
    static constexpr int hop = 16;                 // las campanas se recalculan cada 16 muestras
    static constexpr float depthRangeDb = 18.0f;

    void prepare (double newSampleRate) noexcept
    {
        sampleRate = newSampleRate;
        for (int b = 0; b < numBands; ++b)
        {
            centre[(size_t) b] = 30.0 * std::pow (2.0, b * 0.5);
            g[(size_t) b] = std::tan (pi * std::min (centre[(size_t) b], sampleRate * 0.45) / sampleRate);
            analysis[(size_t) b] = {};
            for (auto& channel : bells)
                channel[(size_t) b] = {};
            setBell (b, 0.0f);
            envelope[(size_t) b] = hopPeak[(size_t) b] = cutDb[(size_t) b] = 0.0f;
        }
        attackCoef = (float) (1.0 - std::exp (-(double) hop / (0.003 * sampleRate)));
        peakDecay = (float) std::exp (-(double) hop / (1.5 * sampleRate));
        recentPeak = 0.0f;
        counter = 0;
    }

    /** Una vez por muestra con el kick, antes de processSample de cada canal. */
    void analyse (float kick, const SpectraParams& p) noexcept
    {
        for (int b = 0; b < numBands; ++b)
        {
            const float band = std::abs ((float) analysis[(size_t) b].bandPass (kick, g[(size_t) b], 1.0 / analysisQ));
            hopPeak[(size_t) b] = std::max (hopPeak[(size_t) b], band);
        }
        if (++counter >= hop)
        {
            counter = 0;
            update (p);
        }
    }

    float processSample (float bass, int channel) noexcept
    {
        double x = bass;
        for (int b = 0; b < numBands; ++b)
            if (active[(size_t) b])
                x = bells[(size_t) channel][(size_t) b].bell (x, bell[(size_t) b]);
        return (float) x;
    }

    /** Corte actual de una banda en dB (para el analizador de la interfaz y para las pruebas). */
    float bandCutDb (int band) const noexcept { return cutDb[(size_t) band]; }
    double bandCentreHz (int band) const noexcept { return centre[(size_t) band]; }

private:
    struct BellCoefs { double a1 = 1.0, a2 = 0.0, a3 = 0.0, k = 1.0, m1 = 0.0; };

    struct Svf   // filtro de variable de estado trapezoidal: estable aunque sus coeficientes cambien cada pocas muestras
    {
        double ic1 = 0.0, ic2 = 0.0;

        double bandPass (double x, double gg, double k) noexcept
        {
            const double a1 = 1.0 / (1.0 + gg * (gg + k)), a2 = gg * a1, a3 = gg * a2;
            const double v3 = x - ic2, v1 = a1 * ic1 + a2 * v3, v2 = ic2 + a2 * ic1 + a3 * v3;
            ic1 = 2.0 * v1 - ic1;
            ic2 = 2.0 * v2 - ic2;
            return k * v1;
        }

        double bell (double x, const BellCoefs& c) noexcept
        {
            const double v3 = x - ic2, v1 = c.a1 * ic1 + c.a2 * v3, v2 = ic2 + c.a2 * ic1 + c.a3 * v3;
            ic1 = 2.0 * v1 - ic1;
            ic2 = 2.0 * v2 - ic2;
            return x + c.m1 * v1;
        }
    };

    void setBell (int b, float db) noexcept
    {
        const double a = std::pow (10.0, (double) db / 40.0), gg = g[(size_t) b], k = 1.0 / (bellQ * a);
        auto& c = bell[(size_t) b];
        c.a1 = 1.0 / (1.0 + gg * (gg + k));
        c.a2 = gg * c.a1;
        c.a3 = gg * c.a2;
        c.k = k;
        c.m1 = k * (a * a - 1.0);
        active[(size_t) b] = db < -0.01f;
    }

    void update (const SpectraParams& p) noexcept
    {
        const float releaseCoef = (float) std::exp (-(double) hop / (std::max (5.0f, p.releaseMs) * 0.001 * sampleRate));
        float strongest = 0.0f;
        for (int b = 0; b < numBands; ++b)
        {
            auto& e = envelope[(size_t) b];
            e = hopPeak[(size_t) b] > e ? e + attackCoef * (hopPeak[(size_t) b] - e) : e * releaseCoef;
            hopPeak[(size_t) b] = 0.0f;
            strongest = std::max (strongest, e);
        }

        // Presencia del golpe: 1 en su pico, 0 cuando ha caído depthRangeDb o está bajo el umbral.
        recentPeak = std::max (recentPeak * peakDecay, strongest);
        const float threshold = std::pow (10.0f, p.thresholdDb / 20.0f);
        float presence = 0.0f;
        if (strongest > threshold && recentPeak > 0.0f)
            presence = std::clamp (1.0f + 20.0f * std::log10 (strongest / recentPeak) / depthRangeDb, 0.0f, 1.0f);

        std::array<float, numBands> weight;
        for (int b = 0; b < numBands; ++b)
        {
            const float w = strongest > 0.0f ? envelope[(size_t) b] / strongest : 0.0f;
            weight[(size_t) b] = w * w * w;            // al cubo: la fuga a las bandas vecinas no cuenta como energía propia
        }

        for (int b = 0; b < numBands; ++b)
        {
            const float neighbours = 0.5f * (weight[(size_t) std::max (0, b - 1)] + weight[(size_t) std::min (numBands - 1, b + 1)]);
            const float w = weight[(size_t) b] + p.smooth * 0.5f * (neighbours - weight[(size_t) b]);
            const float focus = std::clamp ((float) (p.focusHz / centre[(size_t) b]), 0.0f, 1.0f);
            const float target = -p.amount * p.maxCutDb * depthScale * presence * w * focus * focus;
            if (std::abs (target - cutDb[(size_t) b]) > 0.02f)
            {
                cutDb[(size_t) b] = target;
                setBell (b, target);
            }
        }
    }

    static constexpr double analysisQ = 3.0, bellQ = 2.0;
    static constexpr float depthScale = 0.87f;     // calibrado en tests: las campanas vecinas también cortan algo, y sin esto el corte pasaría del nominal

    double sampleRate = 48000.0;
    std::array<double, numBands> centre {}, g {};
    std::array<Svf, numBands> analysis;
    std::array<std::array<Svf, numBands>, 2> bells;
    std::array<BellCoefs, numBands> bell;
    std::array<bool, numBands> active {};
    std::array<float, numBands> envelope {}, hopPeak {}, cutDb {};
    float attackCoef = 1.0f, peakDecay = 1.0f, recentPeak = 0.0f;
    int counter = 0;
};
}
