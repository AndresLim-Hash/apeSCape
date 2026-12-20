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
//
// Aprender (Learned.h): con el transporte en marcha se graban 4 u 8 compases. Por cada golpe se apunta lo que se vio en la
// ventana y, en bandas de 1 ms, lo que sonó de verdad hasta el golpe siguiente. Fuera del hilo de audio se calcula qué giro
// habría sido el mejor para el tramo entero. Al reproducir, en cada golpe cuya posición y huella coinciden con uno aprendido
// se usa ese giro (lo que sigue al golpe ya se sabe) en vez de prolongar la tendencia de la ventana.
#pragma once

#include "../core/Biquad.h"
#include "../phase/Hilbert.h"
#include "Learned.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <memory>

#include <array>
#include <complex>
#include <vector>

namespace ape
{
class Adaptive
{
public:
    static constexpr double maxLookaheadMs = 200.0;
    static constexpr double maxWindowMs = maxLookaheadMs + 10.0;   // + la anticipación del modo Audio (hasta 8 ms)
    static constexpr double maxLearnSeconds = 60.0;               // 8 compases a 32 BPM
    static constexpr double learnTailSeconds = 0.6;               // se sigue grabando tras el bucle: el tramo del último golpe
    static constexpr double learnedSpanSeconds = 0.25;             // tramo para el que se elige el giro aprendido: el cuerpo del golpe
    static constexpr double matchToleranceSeconds = 0.025;        // un golpe es «el aprendido» si cae a menos de esto
    static constexpr float matchTurn = 0.15f;                     // huella: diferencia máxima de giro por cuarto (rad, ~9°)
    static constexpr float matchSpread = 0.2f;                    // y del segundo cuarto al último (~11°; 0,6 Hz con 100 ms)
    static constexpr float matchSeen = 0.25f;                     // huella: diferencia máxima de coherencia vista
    static constexpr double learnedMargin = 0.03;                 // lo aprendido sustituye al directo si gana al menos esto
    static constexpr float minimumImprovement = 0.03f;  // mejora mínima de la coherencia (escala -1..1) para cambiar el giro
    static constexpr float minimumCoherence = 0.15f;    // por debajo, kick y bajo no tienen relación en ese golpe: no se toca

    void prepare (double newSampleRate)
    {
        sampleRate = newSampleRate;
        const size_t capacity = (size_t) (maxWindowMs * 0.001 * sampleRate) + 1;
        for (auto* ring : { &kickI, &kickQ, &magnitude, &cleanRe, &cleanIm, &cleanMagnitude })
            ring->assign (capacity, 0.0f);
        for (auto* filter : { &kickFilter, &iFilter, &qFilter })
        {
            filter->setLowPass2 (sampleRate, 200.0);
            filter->reset();
        }
        kickNet.prepare (sampleRate);
        bassNet.prepare (sampleRate);
        fastRelease = (float) std::exp (-1.0 / (0.010 * sampleRate));
        slowCoef = (float) (1.0 - std::exp (-1.0 / (0.060 * sampleRate)));
        holdoff = (int) (0.08 * sampleRate);
        writeIndex = 0;
        corrections = 0;
        binLength = std::max (1, (int) std::lround (0.001 * sampleRate));
        learnSums.assign ((size_t) (maxLearnSeconds * 1000.0) + 1000, {});
        learnWeights.assign (learnSums.size(), 0.0f);
        if (learnState.load() == (int) LearnState::recording)
            learnState.store ((int) LearnState::failedStopped);
        reset();
    }

    void reset() noexcept
    {
        pendingCount = 0;
        decideIn = -1;
        learnedIn = -1;
        skipLive = false;
        fastEnv = slowEnv = 0.0f;
        sinceOnset = holdoff;
        angle = 0.0f;
        correcting = false;
        // Apagar Adaptive a mitad de un aprendizaje lo anula (lo grabado ya no sigue lo que suena).
        if (learnState.load (std::memory_order_relaxed) == (int) LearnState::recording)
            learnState.store ((int) LearnState::failedOff, std::memory_order_release);
    }

    // --- Aprender. Pedir y anular: hilo de la interfaz. Lo grabado se lee solo en estado `ready`.
    void requestLearn (double beats, int bars) noexcept
    {
        learnBeats = beats;
        learnBarsRequested = bars;
        learnProgress.store (0.0f, std::memory_order_relaxed);
        learnState.store ((int) LearnState::waiting, std::memory_order_release);
    }
    void cancelLearn() noexcept { learnState.store ((int) LearnState::idle, std::memory_order_release); }
    LearnState learnStatus() const noexcept { return (LearnState) learnState.load (std::memory_order_acquire); }
    float learnFraction() const noexcept { return learnProgress.load (std::memory_order_relaxed); }

    /** Hilo de la interfaz, con el estado en `ready`: calcula la tabla a partir de lo grabado y deja el estado en idle.
        Devuelve false si no había ningún golpe aprovechable. */
    bool buildLearnedTable (LearnedTable& out) noexcept
    {
        if (learnStatus() != LearnState::ready)
            return false;
        out = {};
        out.loopBeats = learnBeats;
        out.bars = learnBarsRequested;
        out.windowMs = (float) (1000.0 * learnWindow / sampleRate);
        out.bpm = (float) learnBpm;
        removeSumFrequency();
        const auto segment = [this] (int from, int to, std::complex<double>& sum, double& weight)
        {
            for (int b = std::max (0, from); b < std::min (to, learnBinCount); ++b)
            {
                sum += std::complex<double> (learnSums[(size_t) b]);
                weight += learnWeights[(size_t) b];
            }
        };
        // Lo que suena con el giro de cada golpe: el cuerpo del golpe (250 ms desde el fondo del ducking) y, si el golpe
        // siguiente lo decide Adaptive en directo (que cambia cuando el bajo vuelve), también el principio de ese golpe.
        // Dos pasadas: qué golpes quedan en directo depende de su propio tramo; el anterior, de eso.
        std::vector<char> live ((size_t) decisionCount, 0);
        for (int pass = 0; pass < 2; ++pass)
        {
            out.count = 0;
            for (int d = 0; d < decisionCount && out.count < LearnedTable::maxHits; ++d)
            {
                const auto& decision = decisions[(size_t) d];
                const bool hasNext = d + 1 < decisionCount;
                const int end = std::min (hasNext ? decisions[(size_t) d + 1].bin : learnBinCount,
                                          decision.bin + (int) (learnedSpanSeconds * 1000.0));
                std::complex<double> sum;
                double weight = 0.0;
                segment (decision.bin, end, sum, weight);
                if (pass == 1 && hasNext && live[(size_t) d + 1] && decisions[(size_t) d + 1].hasLive)
                    segment (std::max (end, decisions[(size_t) d + 1].bin), decisions[(size_t) d + 1].liveBin, sum, weight);
                const double norm = weight;
                if (norm < 1.0e-9 || std::abs (decision.seen) < 1.0e-12)
                    continue;
                // x2: de kick·(I + jQ) solo queda, tras el filtro, la mitad (el término de diferencia).
                const auto target = 2.0 * sum / norm;
                const auto w = target * std::conj (decision.seen) / std::abs (decision.seen);
                auto& hit = out.hits[(size_t) out.count++];
                hit = {};
                // Lo que dio en este tramo el giro que eligió Adaptive en directo al grabar, frente al mejor posible.
                if (decision.hasLive)
                {
                    const double liveValue = std::cos (decision.liveAngle) * target.real() + std::sin (decision.liveAngle) * target.imag();
                    hit.live = std::abs (target) - liveValue < learnedMargin;
                }
                if (pass == 0)
                    live[(size_t) d] = hit.live ? 1 : 0;
                hit.position = positionInLoop (decision.ppq, learnBeats);
                hit.wRe = (float) w.real();
                hit.wIm = (float) w.imag();
                hit.turn = decision.turn;
                hit.spread = decision.spread;
                hit.hasTurn = decision.hasTurn;
                hit.seen = decision.seenCoherence;
            }
        }
        learnState.store ((int) LearnState::idle, std::memory_order_release);
        return out.count > 0;
    }

    /** Hilo de audio: la tabla con la que se decide (la entrega el motor desde su buzón). */
    LearnedTable& learnedTable() noexcept { return *table; }
    int learnedUses() const noexcept { return usedLearned.load (std::memory_order_relaxed); }
    int learnedMisses() const noexcept { return missedLearned.load (std::memory_order_relaxed); }
    /** 0 = sin tabla, 1 = se puede usar, 2 = aprendida con otra anticipación, 3 = con otro tempo. */
    int learnedUsability() const noexcept { return usability.load (std::memory_order_relaxed); }
    void resetLearnedCounters() noexcept
    {
        usedLearned.store (0, std::memory_order_relaxed);
        missedLearned.store (0, std::memory_order_relaxed);
    }

    /** Una vez por muestra, con las señales SIN retrasar. window: muestras que tarda la entrada en sonar (la anticipación).
        bassI y bassQ: el bajo tal como se va a oír (con su polaridad y su Delay), antes de girarlo. userAngle: giro manual
        (Fase), en radianes. gainAhead (m): ganancia que tendrá la etapa 1 dentro de m muestras (m = 0, la que se aplica ahora
        al audio retrasado). gainNow: la de ahora. now: posición musical de lo que suena ahora. Devuelve el giro que tiene que
        tener el bajo ahora (manual + corrección). */
    template <typename GainAhead>
    float process (float kick, double bassI, double bassQ, int window, float userAngle, GainAhead&& gainAhead,
                   float gainNow = 1.0f, const MusicalTime& now = {}) noexcept
    {
        clockNow = now;
        const int capacity = (int) kickI.size();
        window = std::clamp (window, 1, capacity - 1);

        // En directo: el kick tal cual por I y Q del bajo (la extrapolación de abajo está ajustada con esta medida).
        const double k = kickFilter.process (kick), i = iFilter.process (bassI), q = qFilter.process (bassQ);
        kickI[(size_t) writeIndex] = (float) (k * i);
        kickQ[(size_t) writeIndex] = (float) (k * q);
        magnitude[(size_t) writeIndex] = (float) (std::abs (k) * std::sqrt (i * i + q * q));

        // Para Aprender, la fase relativa limpia: kick y bajo pasan por dos redes de fase iguales y quedan como señales
        // analíticas (con el mismo retraso, ~10 ms a 50 Hz, que no cambia la relación entre los dos). Su producto no tiene
        // el término a la frecuencia suma que deja multiplicar el kick tal cual, que en tramos de 250 ms desviaba el giro.
        // La red da I + jQ con la fase al revés (su ángulo positivo adelanta): conj(kick) · bajo es kick · conj(bajo) en la
        // convención habitual, y el giro óptimo es su ángulo.
        double kI, kQ, bI, bQ;
        kickNet.process (k, kI, kQ);
        bassNet.process (i, bI, bQ);
        cleanRe[(size_t) writeIndex] = (float) (kI * bI + kQ * bQ);
        cleanIm[(size_t) writeIndex] = (float) (kI * bQ - kQ * bI);
        cleanMagnitude[(size_t) writeIndex] = (float) (std::sqrt (kI * kI + kQ * kQ) * std::sqrt (bI * bI + bQ * bQ));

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
            // Con lo aprendido el giro cambia antes: en el fondo del ducking (o en el golpe), para todo el cuerpo del golpe.
            learnedIn = lowest >= 0.9f ? 0 : bottom;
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
        if (learnedIn >= 0 && learnedIn-- == 0)
            learnedDecision (window, userAngle);
        if (decideIn >= 0 && decideIn-- == 0)
        {
            if (skipLive)
                skipLive = false;                                    // este golpe ya lo ha decidido lo aprendido
            else
                decide (window, userAngle, gainAhead);
            if (liveLogIndex >= 0)
            {
                decisions[(size_t) liveLogIndex].liveAngle = correcting ? angle : userAngle;
                decisions[(size_t) liveLogIndex].hasLive = true;
                decisions[(size_t) liveLogIndex].liveBin = learnBinCount;
                liveLogIndex = -1;
            }
        }

        // 4. Aprender: lo que suena ahora (la entrada de hace `window` muestras, con la ganancia de ahora), en bandas de 1 ms.
        learnStep (window, gainNow);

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

    /** Aprender: en el fondo del ducking de cada golpe. La huella y la referencia de fase salen de kick y bajo SIN el ducking
        (en el fondo el bajo puede estar a cero): lo que se ve en la ventana, en cuatro cuartos. Al grabar se apunta; al
        reproducir, si coincide con un golpe aprendido, se aplica su giro y este golpe ya no se decide en directo. */
    void learnedDecision (int window, float userAngle) noexcept
    {
        const bool recording = learnState.load (std::memory_order_relaxed) == (int) LearnState::recording;
        if (! recording && table->count == 0)
            return;
        const int capacity = (int) kickI.size();
        std::array<std::complex<double>, 4> part {};
        double sm = 0.0;
        for (int n = 0, index = writeIndex; n < window; ++n)
        {
            part[(size_t) std::min (3, 3 - (4 * n) / window)] += std::complex<double> (cleanRe[(size_t) index], cleanIm[(size_t) index]);
            sm += cleanMagnitude[(size_t) index];
            if (--index < 0)
                index = capacity - 1;
        }
        const double norm = sm;
        // Referencia de fase: la segunda mitad de la ventana. Justo tras el golpe, la red de fase aún arrastra la nota
        // anterior, que con un oscilador libre llega cada vez con otra fase.
        const auto seen = part[2] + part[3];
        if (norm < 1.0e-9 || std::abs (seen) < 1.0e-12)
            return;
        // Huella sin el primer cuarto, por lo mismo.
        const auto turn = part[2] * std::conj (part[1]) + part[3] * std::conj (part[2]);
        const bool hasTurn = std::abs (turn) > 1.0e-18 && std::abs (part[1]) > 1.0e-12 && std::abs (part[3]) > 1.0e-12;
        const float turnAngle = hasTurn ? (float) std::arg (turn) : 0.0f;
        const float spread = hasTurn ? (float) std::arg (part[3] * std::conj (part[1])) : 0.0f;
        const float seenCoherence = (float) (std::abs (part[0] + part[1] + part[2] + part[3]) / norm);

        if (recording && clockNow.ppq < learnEndPpq && decisionCount < (int) decisions.size())
        {
            auto& logged = decisions[(size_t) decisionCount];
            logged = {};
            logged.bin = learnBinCount;
            logged.ppq = clockNow.ppq;
            logged.seen = seen;
            logged.turn = turnAngle;
            logged.spread = spread;
            logged.seenCoherence = seenCoherence;
            logged.hasTurn = hasTurn;
            liveLogIndex = decisionCount++;
        }
        if (recording)
            return;                                                   // al grabar decide Adaptive en directo (se apunta qué hace)

        const auto* hit = matchLearned (window, turnAngle, spread, hasTurn, seenCoherence);
        if (hit == nullptr)
            return;
        usedLearned.fetch_add (1, std::memory_order_relaxed);
        if (hit->live)
            return;                                                   // reconocido, y Adaptive en directo ya lo hace bien
        // Lo que sonará en el cuerpo del golpe, a partir de lo visto ahora y de lo aprendido.
        const auto expected = std::complex<double> (hit->wRe, hit->wIm) * seen / std::abs (seen);
        const double reachable = std::abs (expected);
        if (reachable <= minimumCoherence)
            return;                                                   // sin relación aprovechable: que decida Adaptive
        const double manual = std::cos (userAngle) * expected.real() + std::sin (userAngle) * expected.imag();
        lastManualCorrelation = (float) manual;
        lastBestCorrelation = (float) reachable;
        skipLive = true;
        correcting = reachable - manual > minimumImprovement;
        if (correcting)
        {
            angle = (float) std::arg (expected);
            ++corrections;
        }
    }

    /** Hilo de la interfaz: pasa lo grabado (bandas de 1 ms) por un paso bajo de 55 Hz de 8.º orden hacia delante y hacia
        atrás (fase cero: no mueve la fase de nada). Deja la fase relativa entre kick y bajo (que gira a la diferencia de
        sus frecuencias, hasta unos 40 Hz) y quita el término a su suma (80 Hz o más) que trae multiplicar el kick tal cual.
        Por qué no las dos redes de fase: su fase crece con el logaritmo de la frecuencia y, con notas lejanas (un 808 con
        glide), tuerce la relación decenas de grados (~80° entre 50 y 80 Hz). */
    void removeSumFrequency() noexcept
    {
        const int count = learnBinCount;
        if (count < 8)
            return;
        Biquad sections[2];
        const auto pass = [&] (bool forward)
        {
            for (int part = 0; part < 2; ++part)                     // real e imaginaria por separado
            {
                sections[0].setLowPass2 (1000.0, 55.0, 0.5412);
                sections[1].setLowPass2 (1000.0, 55.0, 1.3066);
                for (auto& section : sections)
                    section.reset();
                for (int n = 0; n < count; ++n)
                {
                    auto& bin = learnSums[(size_t) (forward ? n : count - 1 - n)];
                    const double x = part == 0 ? bin.real() : bin.imag();
                    const double y = sections[1].process (sections[0].process (x));
                    bin = part == 0 ? std::complex<float> ((float) y, bin.imag()) : std::complex<float> (bin.real(), (float) y);
                }
            }
        };
        pass (true);
        pass (false);
    }

    static double positionInLoop (double ppq, double loopBeats) noexcept
    {
        const double p = std::fmod (ppq, loopBeats);
        return p < 0.0 ? p + loopBeats : p;
    }

    /** El golpe aprendido que corresponde a este, si la posición y la huella coinciden. */
    const LearnedHit* matchLearned (int window, float turnAngle, float spread, bool hasTurn, float seenCoherence) noexcept
    {
        if (table->count == 0)
        {
            usability.store (0, std::memory_order_relaxed);
            return nullptr;
        }
        if (std::abs (1000.0 * window / sampleRate - table->windowMs) > 0.5)
        {
            usability.store (2, std::memory_order_relaxed);
            return nullptr;
        }
        if (clockNow.valid && std::abs (clockNow.bpm - table->bpm) > 0.005 * table->bpm)
        {
            usability.store (3, std::memory_order_relaxed);
            return nullptr;
        }
        usability.store (1, std::memory_order_relaxed);
        if (! clockNow.valid)
            return nullptr;
        const double position = positionInLoop (clockNow.ppq, table->loopBeats);
        const double tolerance = matchToleranceSeconds * clockNow.bpm / 60.0;
        const LearnedHit* nearest = nullptr;
        double nearestDistance = tolerance;
        for (int h = 0; h < table->count; ++h)
        {
            double distance = std::abs (table->hits[(size_t) h].position - position);
            distance = std::min (distance, table->loopBeats - distance);
            if (distance <= nearestDistance)
            {
                nearestDistance = distance;
                nearest = &table->hits[(size_t) h];
            }
        }
        const bool same = nearest != nullptr && nearest->hasTurn == hasTurn && std::abs (nearest->seen - seenCoherence) < matchSeen
                          && (! hasTurn || (std::abs (std::remainder (turnAngle - nearest->turn, 2.0f * (float) pi)) < matchTurn
                                            && std::abs (std::remainder (spread - nearest->spread, 2.0f * (float) pi)) < matchSpread));
        if (! same)
        {
            missedLearned.fetch_add (1, std::memory_order_relaxed);
            return nullptr;
        }
        return nearest;
    }

    void learnStep (int window, float gainNow) noexcept
    {
        const int state = learnState.load (std::memory_order_acquire);
        if (state == (int) LearnState::waiting)
        {
            if (! clockNow.valid)
                return;
            learnStartPpq = clockNow.ppq;
            learnEndPpq = learnStartPpq + learnBeats;
            learnBpm = clockNow.bpm;
            learnWindow = window;
            learnBinCount = 0;
            binFill = 0;
            binSum = {};
            binWeight = 0.0;
            decisionCount = 0;
            liveLogIndex = -1;
            tailLeft = -1;
            lastPpq = clockNow.ppq;
            learnState.store ((int) LearnState::recording, std::memory_order_relaxed);
            return;
        }
        if (state != (int) LearnState::recording)
            return;

        const auto fail = [this] (LearnState why) { learnState.store ((int) why, std::memory_order_release); };
        if (! clockNow.valid)
            return fail (LearnState::failedStopped);
        const double expected = lastPpq + clockNow.bpm / (60.0 * sampleRate);
        lastPpq = clockNow.ppq;
        if (std::abs (clockNow.ppq - expected) > 0.05 || window != learnWindow)
            return fail (LearnState::failedJump);

        const int capacity = (int) kickI.size();
        const int index = ((writeIndex - window) % capacity + capacity) % capacity;     // lo que suena ahora
        // Suma: el producto del directo (kick tal cual por I y Q del bajo), que no tiene sesgo de fase; su término a la
        // frecuencia suma se quita al analizar, con un filtro de fase cero. Peso: |kick|·|bajo| de las analíticas.
        binSum += std::complex<double> ((double) gainNow * kickI[(size_t) index], (double) gainNow * kickQ[(size_t) index]);
        binWeight += (double) gainNow * cleanMagnitude[(size_t) index];
        if (++binFill >= binLength)
        {
            if (learnBinCount >= (int) learnSums.size())
                return fail (LearnState::failedTooLong);
            learnSums[(size_t) learnBinCount] = std::complex<float> (binSum);
            learnWeights[(size_t) learnBinCount] = (float) binWeight;
            ++learnBinCount;
            binFill = 0;
            binSum = {};
            binWeight = 0.0;
        }
        learnProgress.store ((float) std::clamp ((clockNow.ppq - learnStartPpq) / learnBeats, 0.0, 1.0), std::memory_order_relaxed);
        if (tailLeft < 0 && clockNow.ppq >= learnEndPpq)
            tailLeft = (int) (learnTailSeconds * sampleRate);
        if (tailLeft >= 0 && tailLeft-- == 0)
            learnState.store ((int) LearnState::ready, std::memory_order_release);
    }

    struct Decision
    {
        int bin = 0;
        double ppq = 0.0;
        std::complex<double> seen;
        float turn = 0.0f, spread = 0.0f, seenCoherence = 0.0f, liveAngle = 0.0f;
        int liveBin = 0;                                             // cuándo cambió el giro Adaptive en directo
        bool hasTurn = false, hasLive = false;
    };

    double sampleRate = 48000.0;
    std::vector<float> kickI, kickQ, magnitude, cleanRe, cleanIm, cleanMagnitude;
    MusicalTime clockNow;
    std::unique_ptr<LearnedTable> table = std::make_unique<LearnedTable>();          // fuera de la pila
    std::atomic<int> learnState { (int) LearnState::idle }, usedLearned { 0 }, missedLearned { 0 }, usability { 0 };
    std::atomic<float> learnProgress { 0.0f };
    double learnBeats = 16.0, learnStartPpq = 0.0, learnEndPpq = 0.0, learnBpm = 120.0, lastPpq = 0.0, binWeight = 0.0;
    std::complex<double> binSum;
    int learnBarsRequested = 0, learnWindow = 0, learnBinCount = 0, binLength = 48, binFill = 0, tailLeft = -1, decisionCount = 0;
    std::vector<std::complex<float>> learnSums;
    std::vector<float> learnWeights;
    std::vector<Decision> decisions = std::vector<Decision> ((size_t) LearnedTable::maxHits);
    Biquad kickFilter, iFilter, qFilter;
    HilbertNetwork kickNet, bassNet;
    std::array<int, 16> pending {};
    int learnedIn = -1, liveLogIndex = -1;
    bool skipLive = false;
    int pendingCount = 0, decideIn = -1, writeIndex = 0, corrections = 0, holdoff = 1, sinceOnset = 0;
    float fastEnv = 0.0f, slowEnv = 0.0f, fastRelease = 0.0f, slowCoef = 0.0f;
    bool correcting = false;
    float angle = 0.0f, lastManualCorrelation = 0.0f, lastBestCorrelation = 0.0f;
};
}
