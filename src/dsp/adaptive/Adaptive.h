// Adaptive: mantiene alineados kick y bajo cuando el bajo cambia de nota, girando la fase del bajo en cada golpe.
//
// El bajo sale retrasado `lookahead` (latencia declarada), así que cuando la etapa 1 empieza a devolverlo ya se conoce
// el tramo siguiente del kick y del bajo. En ese momento se calcula, en forma cerrada, el giro de fase que más suma
// las dos señales por debajo de 200 Hz en ese tramo:
//
//     suma(angulo) = cos(angulo) * S(kick * I) + sin(angulo) * S(kick * Q)      ->   angulo optimo = atan2(SQ, SI)
//
// donde I y Q son las dos salidas de la red de Hilbert del bajo. El giro se aplica mientras el bajo sigue a -20 dB o
// menos, de modo que el cambio no se oye. Solo se corrige si la mejora prevista de la correlación supera un margen;
// si no, se conserva el ajuste manual.
#pragma once

#include "../core/Biquad.h"

#include <vector>

namespace ape
{
class Adaptive
{
public:
    static constexpr double maxLookaheadMs = 200.0;
    static constexpr float returnThreshold = 0.1f;     // -20 dB: por debajo, el cambio de fase no se oye
    static constexpr float minimumImprovement = 0.05f; // mejora de correlación mínima para corregir
    static constexpr float minimumCoherence = 0.7f;  // correlación mínima alcanzable para fiarse de la medida

    void prepare (double newSampleRate)
    {
        sampleRate = newSampleRate;
        const size_t capacity = (size_t) (maxLookaheadMs * 0.001 * sampleRate) + 1;
        for (auto* ring : { &kickPlain, &kickI, &kickQ, &magnitude })
            ring->assign (capacity, 0.0f);
        for (auto* filter : { &kickFilter, &plainFilter, &iFilter, &qFilter })
        {
            filter->setLowPass2 (sampleRate, 200.0);
            filter->reset();
        }
        writeIndex = 0;
        wasBelow = false;
        correcting = false;
        corrections = 0;
    }

    void reset() noexcept
    {
        correcting = false;
        wasBelow = false;
    }

    /** Una vez por muestra, con las señales SIN retrasar. window: muestras de anticipación (= latencia de este modo).
        stageOneGain: ganancia de la etapa 1 que se está aplicando ahora al audio retrasado. userAngle: giro manual, en radianes.
        gainAhead (m): ganancia que tendrá la etapa 1 dentro de m muestras; pondera cada instante por lo que va a sonar el bajo.
        Devuelve el giro que hay que aplicar ahora (manual + corrección). */
    template <typename GainAhead>
    float process (float kick, double bassPlain, double bassI, double bassQ, int window, float stageOneGain, float userAngle, GainAhead&& gainAhead) noexcept
    {
        const int capacity = (int) kickI.size();
        window = std::clamp (window, 1, capacity - 1);
        const bool manualIsPlain = std::abs (userAngle) < 1.0e-4f;      // sin giro manual, el punto de partida es el bajo tal cual

        const double k = kickFilter.process (kick), i = iFilter.process (bassI), q = qFilter.process (bassQ);
        kickPlain[(size_t) writeIndex] = (float) (k * plainFilter.process (bassPlain));
        kickI[(size_t) writeIndex] = (float) (k * i);
        kickQ[(size_t) writeIndex] = (float) (k * q);
        magnitude[(size_t) writeIndex] = (float) (std::abs (k) * std::sqrt (i * i + q * q));

        // El bajo empieza a volver: lo ya analizado (las últimas `window` muestras sin retrasar) es lo que va a sonar ahora.
        const bool below = stageOneGain < returnThreshold;
        if (wasBelow && ! below)
        {
            double si = 0.0, sq = 0.0, sp = 0.0, sm = 0.0;
            for (int n = 0, index = writeIndex; n < window; ++n)       // n = 0 es la muestra más reciente: sonará dentro de `window`
            {
                const double gain = gainAhead (window - n);
                sp += gain * kickPlain[(size_t) index];
                si += gain * kickI[(size_t) index];
                sq += gain * kickQ[(size_t) index];
                sm += gain * magnitude[(size_t) index];
                if (--index < 0)
                    index = capacity - 1;
            }

            // Se normaliza por la suma de módulos: la coherencia mide si la fase relativa se mantiene en el tramo, sin que
            // influya que el kick decaiga mientras el bajo sube. Con fase constante vale 1; si la fase gira, cae hacia 0.
            const double norm = sm * (2.0 / pi) * 0.5;
            if (norm > 1.0e-9)
            {
                const double manual = (manualIsPlain ? sp : std::cos (userAngle) * si + std::sin (userAngle) * sq) / norm;
                const double best = std::sqrt (si * si + sq * sq) / norm;
                lastManualCorrelation = (float) manual;
                lastBestCorrelation = (float) best;
                // Solo se corrige si kick y bajo son de verdad coherentes en el tramo (misma zona de frecuencia): si no lo
                // son, su fase relativa gira sola y un giro que acierta al principio falla después.
                correcting = best - manual > minimumImprovement && best > minimumCoherence;
                if (correcting)
                {
                    angle = (float) std::atan2 (sq, si);
                    ++corrections;
                }
            }
        }
        wasBelow = below;

        if (++writeIndex >= capacity)
            writeIndex = 0;
        return correcting ? angle : userAngle;
    }

    /** Hay una corrección en vigor: el bajo tiene que pasar por la red de fase. Sin corrección y sin giro manual, pasa intacto. */
    bool isCorrecting() const noexcept { return correcting; }

    int correctionCount() const noexcept { return corrections; }
    float manualCorrelation() const noexcept { return lastManualCorrelation; }
    float bestCorrelation() const noexcept { return lastBestCorrelation; }

private:
    double sampleRate = 48000.0;
    std::vector<float> kickPlain, kickI, kickQ, magnitude;
    Biquad kickFilter, plainFilter, iFilter, qFilter;
    int writeIndex = 0, corrections = 0;
    bool wasBelow = false, correcting = false;
    float angle = 0.0f, lastManualCorrelation = 0.0f, lastBestCorrelation = 0.0f;
};
}
