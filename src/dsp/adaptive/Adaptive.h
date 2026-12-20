// Adaptive: pone en fase el bajo con el kick en cada golpe, también cuando el bajo cambia de nota o su fase cambia de un
// golpe a otro (un oscilador libre). Es la parte de apeSCape que corrige nota a nota; Auto pone un ajuste fijo.
//
// El audio sale retrasado `window` muestras (la anticipación, declarada como latencia), así que en cada golpe ya se
// conoce lo que van a hacer kick y bajo en los `window` siguientes. Con eso se calcula, en forma cerrada, el giro de fase
// del bajo que más lo suma al kick por debajo de 200 Hz en ese tramo, ponderado por lo que va a sonar el bajo (la
// ganancia futura de la etapa 1):
//
//     suma(angulo) = cos(angulo) * S(g * kick * I) + sin(angulo) * S(g * kick * Q)   ->   angulo optimo = atan2(SQ, SI)
//
// donde I y Q son las dos salidas de la red de fase del bajo (90° entre sí). Con Adaptive el bajo pasa siempre por la red,
// así que el punto de partida (giro 0) y los giros se comparan con la misma señal.
//
// Cuándo se decide: en cada golpe del kick, cuando el bajo empieza a volver del ducking (ha recuperado un 10 % de lo que
// bajó: con la etapa 1 al 100 %, a unos -20 dB, donde el cambio no se oye) o, si la etapa 1 apenas baja el bajo, en el propio
// golpe (lo tapa el ataque del kick). El giro nuevo se alcanza deslizándolo (Engine), sin bajar el volumen a mitad de camino.
//
// Límite físico (ver docs/13-auto-align.md): si la nota del bajo no es la del kick, su fase relativa gira sola (41 Hz contra
// 50 Hz: una vuelta cada 110 ms). Un giro por golpe solo puede alinearlos donde más coinciden, no durante todo el golpe.
#pragma once

#include "../core/Biquad.h"

#include <array>
#include <complex>
#include <vector>

namespace ape
{
class Adaptive
{
public:
    static constexpr double maxLookaheadMs = 200.0;
    static constexpr float minimumImprovement = 0.03f;  // mejora mínima de la coherencia (escala -1..1) para cambiar el giro
    static constexpr float minimumCoherence = 0.15f;    // por debajo, kick y bajo no tienen relación en ese golpe: no se toca

    void prepare (double newSampleRate)
    {
        sampleRate = newSampleRate;
        const size_t capacity = (size_t) (maxLookaheadMs * 0.001 * sampleRate) + 1;
        for (auto* ring : { &kickI, &kickQ, &magnitude })
            ring->assign (capacity, 0.0f);
        for (auto* filter : { &kickFilter, &iFilter, &qFilter })
        {
            filter->setLowPass2 (sampleRate, 200.0);
            filter->reset();
        }
        fastRelease = (float) std::exp (-1.0 / (0.010 * sampleRate));
        slowCoef = (float) (1.0 - std::exp (-1.0 / (0.060 * sampleRate)));
        holdoff = (int) (0.08 * sampleRate);
        writeIndex = 0;
        corrections = 0;
        reset();
    }

    void reset() noexcept
    {
        pendingCount = 0;
        decideIn = -1;
        fastEnv = slowEnv = 0.0f;
        sinceOnset = holdoff;
        angle = 0.0f;
        correcting = false;
    }

    /** Una vez por muestra, con las señales SIN retrasar. window: muestras de anticipación (= latencia de este modo).
        userAngle: giro manual (Fase), en radianes. gainAhead (m): ganancia que tendrá la etapa 1 dentro de m muestras (m = 0,
        la que se aplica ahora al audio retrasado). Devuelve el giro que tiene que tener el bajo ahora (manual + corrección). */
    template <typename GainAhead>
    float process (float kick, double bassI, double bassQ, int window, float userAngle, GainAhead&& gainAhead) noexcept
    {
        const int capacity = (int) kickI.size();
        window = std::clamp (window, 1, capacity - 1);

        const double k = kickFilter.process (kick), i = iFilter.process (bassI), q = qFilter.process (bassQ);
        kickI[(size_t) writeIndex] = (float) (k * i);
        kickQ[(size_t) writeIndex] = (float) (k * q);
        magnitude[(size_t) writeIndex] = (float) (std::abs (k) * std::sqrt (i * i + q * q));

        // 1. Ataques del kick (sin retrasar). Sonarán dentro de `window` muestras: se apuntan para entonces.
        const float level = std::abs (kick), previousSlow = slowEnv;
        fastEnv = std::max (level, fastEnv * fastRelease);
        slowEnv += slowCoef * (fastEnv - slowEnv);
        if (++sinceOnset > holdoff && level > 0.003f && fastEnv > 3.0f * previousSlow + 0.002f)
        {
            sinceOnset = 0;
            if (pendingCount < (int) pending.size())
                pending[(size_t) pendingCount++] = window;
        }

        // 2. Un golpe llega a la salida: se decide cuándo cambiar el giro. Si la etapa 1 baja el bajo, en el fondo del
        //    ducking (el bajo apenas se oye); si no, ahora mismo (lo tapa el ataque del kick).
        for (int p = 0; p < pendingCount;)
        {
            if (--pending[(size_t) p] > 0)
            {
                ++p;
                continue;
            }
            pending[(size_t) p] = pending[(size_t) --pendingCount];
            // El fondo del ducking de este golpe y el instante en que el bajo empieza a volver (ha recuperado un 10 % de lo
            // que bajó). Se decide entonces: la ventana analizada cubre la vuelta del bajo, que es donde suenan los dos.
            const int horizon = std::max (window, (int) (0.3 * sampleRate));
            int bottom = 0;
            float lowest = gainAhead (0);
            for (int m = 16; m < horizon; m += 16)
            {
                const float g = gainAhead (m);
                if (g < lowest - 1.0e-4f)
                {
                    lowest = g;
                    bottom = m;
                }
            }
            if (lowest >= 0.9f)
                decideIn = 0;                                        // la etapa 1 apenas baja el bajo: en el golpe
            else
            {
                const float returning = lowest + 0.1f * (1.0f - lowest);
                int m = bottom;
                while (m < horizon && gainAhead (m) < returning)
                    m += 16;
                decideIn = std::min (m, horizon);
            }
        }

        // 3. Ha llegado el momento: lo que hay en el anillo es lo que va a sonar en los `window` siguientes.
        if (decideIn >= 0 && decideIn-- == 0)
            decide (window, userAngle, gainAhead);

        if (++writeIndex >= capacity)
            writeIndex = 0;
        return correcting ? angle : userAngle;
    }

    int correctionCount() const noexcept { return corrections; }
    float manualCorrelation() const noexcept { return lastManualCorrelation; }
    float bestCorrelation() const noexcept { return lastBestCorrelation; }

private:
    template <typename GainAhead>
    void decide (int window, float userAngle, GainAhead& gainAhead) noexcept
    {
        const int capacity = (int) kickI.size();
        // Cuatro cuartos de la ventana (el primero es el que sonará antes): su suma da la fase relativa en cada cuarto. Con
        // cuartos se mide sin equivocarse de sentido un giro de hasta 20 Hz de diferencia entre bajo y kick (con 100 ms).
        std::array<std::complex<double>, 4> part {};
        double sm = 0.0;
        for (int n = 0, index = writeIndex; n < window; ++n)       // n = 0 es la muestra más reciente: sonará dentro de `window`
        {
            const double gain = gainAhead (window - n);
            const std::complex<double> z (gain * kickI[(size_t) index], gain * kickQ[(size_t) index]);
            part[(size_t) std::min (3, 3 - (4 * n) / window)] += z;
            sm += gain * magnitude[(size_t) index];
            if (--index < 0)
                index = capacity - 1;
        }
        // Normalizado para que dos senos en fase den 1 (sm cuenta |kick|·|bajo|; la media de cos² frente a la de |cos| es pi/4).
        const double norm = sm * pi / 4.0;
        if (norm < 1.0e-9)
            return;                                                  // sin kick o sin bajo en el tramo: se deja como está
        const auto seen = part[0] + part[1] + part[2] + part[3];

        // Lo que no se ve todavía: si la nota del bajo no es la del kick, su fase relativa sigue girando al ritmo que giró de
        // un cuarto al siguiente, y el peso baja lo que bajó (el kick se apaga). Se prolonga esa tendencia (serie geométrica)
        // y se elige el giro que más suma en todo el golpe, no solo en la ventana.
        auto total = seen;
        std::complex<double> turn;
        for (size_t q = 1; q < part.size(); ++q)
            turn += part[q] * std::conj (part[q - 1]);               // giro entre cuartos seguidos, ponderado por su peso
        if (std::abs (turn) > 1.0e-18 && std::abs (part[0]) > 1.0e-12 && std::abs (part[3]) > 1.0e-12)
        {
            const double decay = std::min (0.7, std::pow (std::abs (part[3]) / std::abs (part[0]), 1.0 / 3.0));   // por cuarto
            const auto step = decay * turn / std::abs (turn);
            total = seen + part[3] * step / (1.0 - step);
        }
        const double manual = (std::cos (userAngle) * seen.real() + std::sin (userAngle) * seen.imag()) / norm;
        const double best = std::abs (seen) / norm;
        const double chosen = std::arg (total);
        const double chosenInWindow = (std::cos (chosen) * seen.real() + std::sin (chosen) * seen.imag()) / norm;
        lastManualCorrelation = (float) manual;
        lastBestCorrelation = (float) best;
        correcting = best > minimumCoherence && chosenInWindow - manual > minimumImprovement;
        if (correcting)
        {
            angle = (float) chosen;
            ++corrections;
        }
    }

    double sampleRate = 48000.0;
    std::vector<float> kickI, kickQ, magnitude;
    Biquad kickFilter, iFilter, qFilter;
    std::array<int, 16> pending {};
    int pendingCount = 0, decideIn = -1, writeIndex = 0, corrections = 0, holdoff = 1, sinceOnset = 0;
    float fastEnv = 0.0f, slowEnv = 0.0f, fastRelease = 0.0f, slowCoef = 0.0f;
    bool correcting = false;
    float angle = 0.0f, lastManualCorrelation = 0.0f, lastBestCorrelation = 0.0f;
};
}
