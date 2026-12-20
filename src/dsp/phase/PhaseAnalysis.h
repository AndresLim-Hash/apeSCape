// Auto (Alineación): análisis de la relación entre el kick (sidechain) y el bajo (entrada) a partir de varios
// golpes grabados por AlignCapture. Se ejecuta fuera del hilo de audio.
//
// Por qué así (ver docs/13-auto-align.md):
//  * Kick y bajo no son la misma señal. Solo cuando lo son (el mismo sonido en las dos pistas, una toma doble,
//    un kick reforzado con su copia) existe un retardo único y bien definido: la correlación de banda ancha tiene
//    un pico alto, estrecho y sin rivales. Entonces se corrige el retardo exacto (con fracciones de muestra) y la
//    polaridad por separado: el signo del pico.
//  * Con instrumentos distintos, lo que importa es cómo suman en graves mientras suena el kick. Ahí un retardo y
//    un giro de fase son intercambiables (retrasar media onda de 50 Hz es invertir a 50 Hz), y la curva de
//    correlación en graves es casi periódica: «el mayor valor en 0..20 ms» es casi azar. Se busca la corrección
//    con mejor suma en graves, pero cada milisegundo de retardo tiene que ganarse (un retardo largo cambia cuándo
//    suena el bajo, y eso la medida de fase no lo ve): la polaridad sola gana a un retardo de 16 ms que suma
//    un poco más.
//  * Si no hay kick, si una de las dos señales no tiene graves, si la relación cambia de golpe a golpe o si la
//    mejor suma posible es pobre, no se propone nada.
//  * El bajo que llega tarde no se puede adelantar sin latencia: se dice, y solo se propone lo que mejore dentro
//    del rango (retrasar e invertir para sumar mejor en graves), como corrección parcial.
//  * Se analiza lo que suena (la salida del plugin, con el ducking): kick y bajo solo interactúan donde suenan los dos,
//    y el multibanda también gira la fase de los graves. La corrección es un cambio sobre lo que ya hay puesto.
//  * Si cada golpe tiene relación pero distinta (el bajo cambia de nota o su oscilador va libre), un ajuste fijo no
//    sirve: se dice y se remite a Adaptive, que corrige golpe a golpe.
#pragma once

#include "Alignment.h"

#include <complex>
#include <vector>

namespace ape
{
enum class AlignStatus
{
    none,
    ok,                 // corrección propuesta (y, en el plugin, aplicada y comprobada)
    noKick,             // no llegó ningún ataque de kick medible al sidechain
    kickTooWeak,        // el kick no tiene graves suficientes
    bassTooWeak,        // el bajo no tiene graves mientras suena el kick
    noRelation,         // ni la mejor corrección haría que sumen de forma apreciable
    inconsistent,       // cada golpe pide algo distinto: no hay una relación estable
    variesPerHit,       // en cada golpe hay relación, pero cambia de uno a otro (notas, oscilador libre): es trabajo de Adaptive
    alreadyAligned,     // lo que hay ya suma prácticamente lo mismo que lo mejor posible
    notImproved,        // (plugin) aplicado, pero al volver a medir no mejoró: se deshizo
    notVerified,        // (plugin) aplicado, pero no llegó ningún kick para comprobarlo
    cancelled           // (plugin) se soltó Auto antes de terminar
};

struct AlignEstimate
{
    AlignStatus status = AlignStatus::none;
    int hits = 0;
    double kickLevelDb = -200.0, bassLevelDb = -200.0;     // nivel RMS en graves durante los golpes

    // Relación temporal: solo si las dos señales comparten forma de onda, en banda ancha (el mismo sonido) o al menos
    // en graves (el mismo sonido filtrado: una capa de sub de un kick, por ejemplo).
    bool timeDefined = false, timeFromBroadband = false;
    double broadbandPeak = 0.0;     // 0..1
    double lowPeak = 0.0;           // 0..1
    double lagMs = 0.0;             // + el bajo se adelanta (hay que retrasarlo), - llega tarde
    bool bassLate = false;

    // En graves, sin corrección: fase del bajo respecto al kick (grados, +: el bajo adelanta) y coherencia.
    double lowPhaseDegrees = 0.0;
    double lowCoherenceRaw = 0.0;

    // Propuesta.
    double delayMs = 0.0;
    bool invert = false;
    double predicted = 0.0;         // coherencia en graves que tendrá la propuesta
    double consistency = 1.0;       // 1: todos los golpes piden lo mismo
    double perHitCoherence = 0.0;   // coherencia media de cada golpe con su propio mejor giro (alta: cada golpe tiene relación)
    bool adaptiveWouldHelp = false; // corregir golpe a golpe (Adaptive) daría bastante más que el mejor ajuste fijo
    double measuredBefore = 0.0;    // coherencia en graves del bajo tal como sale ahora del plugin (antes de cambiar nada)
    double predictedBroad = 0.0, measuredBeforeBroad = 0.0;   // lo mismo en banda ancha (cuenta cuando timeDefined)

    /** La medida que decide y con la que se comprueba: banda ancha si las señales comparten forma de onda, graves si no. */
    bool broadbandDecides() const noexcept { return timeDefined && timeFromBroadband && ! bassLate; }
};

namespace analysis
{
inline constexpr double windowBeforeMs = 2.0, windowMs = 250.0, maxLagMs = 20.0;   // 250 ms: abarca la vuelta del bajo tras el ducking
inline constexpr double minLevel = 1.0e-3;                 // -60 dBFS RMS en graves
inline constexpr double minCoherence = 0.2;                // por debajo, sumar «mejor» es inapreciable
inline constexpr double minImprovement = 0.05;            // en graves
inline constexpr double perHitVaries = 0.3;               // coherencia por golpe a partir de la cual «cambia en cada golpe»
inline constexpr double alreadyGood = 0.3;                // «ya suman bien» solo si lo que suena llega a esto
inline constexpr double minVerified = 0.15;               // al comprobar en graves: tienen que sumar, no solo cancelarse menos
inline constexpr double minImprovementBroad = 0.005;      // en banda ancha (misma señal): 0,5 ms ya es un filtro de peine audible
inline constexpr double delayCostPerMs = 0.01;             // un retardo de 10 ms tiene que ganar 0,1 de coherencia
inline constexpr double timePeak = 0.5, timeRival = 0.85;  // relación temporal (banda ancha): pico >= 0,5 y sin rival por encima del 85 %
inline constexpr double lowTimePeak = 0.9, lowTimeRival = 0.8;   // en graves hace falta casi la misma onda y un pico claramente único

inline void fft (std::vector<std::complex<double>>& a, bool inverse)
{
    const size_t n = a.size();
    for (size_t i = 1, j = 0; i < n; ++i)
    {
        size_t bit = n >> 1;
        for (; j & bit; bit >>= 1)
            j ^= bit;
        j ^= bit;
        if (i < j)
            std::swap (a[i], a[j]);
    }
    for (size_t len = 2; len <= n; len <<= 1)
    {
        const double angle = 2.0 * pi / (double) len * (inverse ? 1.0 : -1.0);
        const std::complex<double> step (std::cos (angle), std::sin (angle));
        for (size_t i = 0; i < n; i += len)
        {
            std::complex<double> w (1.0, 0.0);
            for (size_t k = 0; k < len / 2; ++k)
            {
                const auto u = a[i + k], v = a[i + k + len / 2] * w;
                a[i + k] = u + v;
                a[i + k + len / 2] = u - v;
                w *= step;
            }
        }
    }
    if (inverse)
        for (auto& x : a)
            x /= (double) n;
}

enum class Band { low, broad };

/** Filtro de la banda (causal, el mismo para kick y bajo, así que no cambia el retardo entre ellos).
    Graves: 25-180 Hz (Butterworth de 4.º orden arriba). Banda ancha: 30 Hz-5 kHz. */
inline std::vector<double> filtered (const std::vector<float>& x, double rate, Band band)
{
    Biquad hp, lp1, lp2;
    if (band == Band::low)
    {
        hp.setHighPass2 (rate, 25.0);
        lp1.setLowPass2 (rate, 180.0, 0.54119610014619698);
        lp2.setLowPass2 (rate, 180.0, 1.3065629648763766);
    }
    else
    {
        hp.setHighPass2 (rate, 30.0);
        lp1.setLowPass2 (rate, std::min (5000.0, rate * 0.4));
    }
    std::vector<double> y (x.size());
    for (size_t i = 0; i < x.size(); ++i)
    {
        double v = lp1.process (hp.process (x[i]));
        if (band == Band::low)
            v = lp2.process (v);
        y[i] = v;
    }
    return y;
}

/** Correlación del kick de un golpe con el bajo, para los desfases d = -L..L (índice m = L - d): suma, energía
    del tramo de bajo y la misma suma en cuadratura (señal analítica, para la fase). Vía FFT. */
struct HitCorrelation
{
    std::vector<double> sum, quadrature, bassEnergy;
    std::vector<double> envelope;   // suma de |kick analítico|·|bajo analítico| para cada desfase (solo si se pide)
    double kickEnergy = 0.0;
};

/** Señal analítica (FFT) de un tramo: su módulo es la envolvente. */
inline std::vector<double> envelopeOf (const std::vector<double>& x, int from, int length)
{
    size_t n = 1;
    while (n < (size_t) length * 2)
        n <<= 1;
    std::vector<std::complex<double>> a (n);
    for (int i = 0; i < length; ++i)
        a[(size_t) i] = x[(size_t) (from + i)];
    fft (a, false);
    for (size_t k = 1; k < n; ++k)
        a[k] *= k < n / 2 ? 2.0 : (k == n / 2 ? 1.0 : 0.0);
    fft (a, true);
    std::vector<double> e ((size_t) length);
    for (int i = 0; i < length; ++i)
        e[(size_t) i] = std::abs (a[(size_t) i]);
    return e;
}

inline HitCorrelation correlate (const std::vector<double>& kick, const std::vector<double>& bass, int windowStart, int windowLength, int maxLag,
                                 bool withEnvelope = false)
{
    const int bassStart = windowStart - maxLag, bassLength = windowLength + 2 * maxLag;
    size_t n = 1;
    while (n < (size_t) (bassLength + windowLength))
        n <<= 1;
    std::vector<std::complex<double>> x (n), y (n);
    HitCorrelation r;
    for (int i = 0; i < windowLength; ++i)
    {
        x[(size_t) i] = kick[(size_t) (windowStart + i)];
        r.kickEnergy += kick[(size_t) (windowStart + i)] * kick[(size_t) (windowStart + i)];
    }
    std::vector<double> prefix ((size_t) bassLength + 1, 0.0);
    for (int i = 0; i < bassLength; ++i)
    {
        const double b = bass[(size_t) (bassStart + i)];
        y[(size_t) i] = b;
        prefix[(size_t) i + 1] = prefix[(size_t) i] + b * b;
    }
    fft (x, false);
    fft (y, false);
    for (size_t k = 0; k < n; ++k)
    {
        const double analytic = k == 0 || k == n / 2 ? 1.0 : (k < n / 2 ? 2.0 : 0.0);
        x[k] = std::conj (x[k]) * y[k] * analytic;
    }
    fft (x, true);
    const int lags = 2 * maxLag + 1;
    r.sum.resize ((size_t) lags);
    r.quadrature.resize ((size_t) lags);
    r.bassEnergy.resize ((size_t) lags);
    for (int m = 0; m < lags; ++m)
    {
        r.sum[(size_t) m] = x[(size_t) m].real();
        r.quadrature[(size_t) m] = x[(size_t) m].imag();
        r.bassEnergy[(size_t) m] = prefix[(size_t) (m + windowLength)] - prefix[(size_t) m];
    }
    if (withEnvelope)
    {
        // Correlación de las envolventes: el peso de cada desfase es lo que suenan kick y bajo a la vez.
        const auto kickEnvelope = envelopeOf (kick, windowStart, windowLength);
        const auto bassEnvelope = envelopeOf (bass, bassStart, bassLength);
        std::vector<std::complex<double>> u (n), v (n);
        for (int i = 0; i < windowLength; ++i) u[(size_t) i] = kickEnvelope[(size_t) i];
        for (int i = 0; i < bassLength; ++i) v[(size_t) i] = bassEnvelope[(size_t) i];
        fft (u, false);
        fft (v, false);
        for (size_t k = 0; k < n; ++k)
            u[k] = std::conj (u[k]) * v[k];
        fft (u, true);
        r.envelope.resize ((size_t) lags);
        for (int m = 0; m < lags; ++m)
            r.envelope[(size_t) m] = u[(size_t) m].real();
    }
    return r;
}

/** Vértice de la parábola por tres puntos (desplazamiento respecto al central, entre -1 y 1). */
inline double parabolaOffset (double before, double centre, double after)
{
    const double denominator = before - 2.0 * centre + after;
    return std::abs (denominator) > 1.0e-15 ? std::clamp (0.5 * (before - after) / denominator, -1.0, 1.0) : 0.0;
}

inline double dbOf (double rms) { return rms > 1.0e-12 ? 20.0 * std::log10 (rms) : -200.0; }
}

/** Cómo suman kick y bajo en los golpes grabados, sin desfase. En graves, la fase media ponderada por lo que suenan los dos a
    la vez (+1 en fase, -1 en contrafase; no le afecta que el ducking quite el bajo al principio del golpe). En banda ancha,
    la coherencia normalizada por energías (cuánto se parecen las formas de onda). Es la medida con la que se comparan el
    antes y el después. Devuelve false si no hay golpes o no hay señal. */
inline bool measureCoherence (const AlignCapture& capture, double& coherence, analysis::Band band = analysis::Band::low)
{
    using namespace analysis;
    const double rate = capture.rate();
    const int start = capture.onsetIndex() - (int) std::lround (windowBeforeMs * 0.001 * rate);
    const int length = (int) std::lround (windowMs * 0.001 * rate);
    double kb = 0.0, kk = 0.0, bb = 0.0, weight = 0.0;
    for (int h = 0; h < capture.hitCount(); ++h)
    {
        const auto k = filtered (capture.kickHit (h), rate, band), b = filtered (capture.bassHit (h), rate, band);
        if (band == Band::low)
        {
            const auto kickEnvelope = envelopeOf (k, start, length), bassEnvelope = envelopeOf (b, start, length);
            for (int i = 0; i < length; ++i)
                weight += kickEnvelope[(size_t) i] * bassEnvelope[(size_t) i];
        }
        for (int i = start; i < start + length; ++i)
        {
            kb += k[(size_t) i] * b[(size_t) i];
            kk += k[(size_t) i] * k[(size_t) i];
            bb += b[(size_t) i] * b[(size_t) i];
        }
    }
    if (kk * bb < 1.0e-20 || (band == Band::low && weight < 1.0e-12))
        return false;
    coherence = band == Band::low ? std::clamp (2.0 * kb / weight, -1.0, 1.0) : kb / std::sqrt (kk * bb);
    return true;
}

/** Analiza los golpes grabados a la salida del plugin (`heard`: el kick del sidechain y el bajo tal como suena, con el
    ducking, el multibanda, la mezcla y el Delay, la polaridad y la Fase que haya puestos) y propone cuánto cambiar el
    Delay y si invertir la polaridad para que el bajo sume mejor con el kick donde de verdad suenan los dos. La propuesta
    (delayMs, invert) es el valor final, ya sumado a `currentDelayMs` y combinado con `currentInvert`. */
inline AlignEstimate estimateAlignment (const AlignCapture& heard, double currentDelayMs, bool currentInvert)
{
    using namespace analysis;
    AlignEstimate e;
    e.hits = heard.hitCount();
    if (e.hits == 0)
    {
        e.status = AlignStatus::noKick;
        return e;
    }

    const double rate = heard.rate();
    const int start = heard.onsetIndex() - (int) std::lround (windowBeforeMs * 0.001 * rate);
    const int length = (int) std::lround (windowMs * 0.001 * rate);
    const int maxLag = (int) std::lround (maxLagMs * 0.001 * rate);
    const int lags = 2 * maxLag + 1;
    const auto msOf = [rate] (double samples) { return 1000.0 * samples / rate; };

    // Cambios posibles del Delay (d = maxLag - m muestras): el resultado tiene que quedar entre 0 y 20 ms.
    const double current = std::clamp (currentDelayMs, 0.0, maxLagMs) * 0.001 * rate;
    const int lowestM = std::clamp ((int) std::ceil (maxLag - (maxLag - current)), 0, lags - 1);       // d <= 20 ms - actual
    const int highestM = std::clamp ((int) std::floor (maxLag + current), 0, lags - 1);                // d >= -actual

    // --- Correlaciones de cada golpe, en graves y en banda ancha, y su suma.
    std::vector<HitCorrelation> low, broad;
    for (int h = 0; h < e.hits; ++h)
    {
        low.push_back (correlate (filtered (heard.kickHit (h), rate, Band::low), filtered (heard.bassHit (h), rate, Band::low), start, length, maxLag, true));
        broad.push_back (correlate (filtered (heard.kickHit (h), rate, Band::broad), filtered (heard.bassHit (h), rate, Band::broad), start, length, maxLag));
    }
    const auto total = [lags] (const std::vector<HitCorrelation>& per)
    {
        HitCorrelation t;
        t.sum.assign ((size_t) lags, 0.0);
        t.quadrature.assign ((size_t) lags, 0.0);
        t.bassEnergy.assign ((size_t) lags, 0.0);
        if (! per.empty() && ! per.front().envelope.empty())
            t.envelope.assign ((size_t) lags, 0.0);
        for (const auto& c : per)
        {
            t.kickEnergy += c.kickEnergy;
            for (int m = 0; m < lags; ++m)
            {
                t.sum[(size_t) m] += c.sum[(size_t) m];
                t.quadrature[(size_t) m] += c.quadrature[(size_t) m];
                t.bassEnergy[(size_t) m] += c.bassEnergy[(size_t) m];
                if (! t.envelope.empty())
                    t.envelope[(size_t) m] += c.envelope[(size_t) m];
            }
        }
        return t;
    };
    const auto lowTotal = total (low), broadTotal = total (broad);
    // Forma de onda (banda ancha, y detección de «el mismo sonido»): correlación normalizada por energías.
    const auto normalised = [] (const HitCorrelation& c, int m)
    {
        const double energy = c.kickEnergy * c.bassEnergy[(size_t) m];
        return energy > 1.0e-30 ? c.sum[(size_t) m] / std::sqrt (energy) : 0.0;
    };
    // Fase en graves (lo que decide): media ponderada por lo que suenan los dos a la vez. +1 en fase, -1 en contrafase.
    const auto phase = [] (const HitCorrelation& c, int m)
    {
        return c.envelope[(size_t) m] > 1.0e-30 ? std::clamp (2.0 * c.sum[(size_t) m] / c.envelope[(size_t) m], -1.0, 1.0) : 0.0;
    };

    // --- ¿Hay señal en graves?
    e.kickLevelDb = dbOf (std::sqrt (lowTotal.kickEnergy / (double) (e.hits * length)));
    e.bassLevelDb = dbOf (std::sqrt (lowTotal.bassEnergy[(size_t) maxLag] / (double) (e.hits * length)));
    if (lowTotal.kickEnergy / (double) (e.hits * length) < minLevel * minLevel)
    {
        e.status = AlignStatus::kickTooWeak;
        return e;
    }
    if (lowTotal.bassEnergy[(size_t) maxLag] / (double) (e.hits * length) < minLevel * minLevel)
    {
        e.status = AlignStatus::bassTooWeak;
        return e;
    }
    e.lowCoherenceRaw = phase (lowTotal, maxLag);
    e.lowPhaseDegrees = std::atan2 (lowTotal.quadrature[(size_t) maxLag], lowTotal.sum[(size_t) maxLag]) * 180.0 / pi;
    e.measuredBefore = e.lowCoherenceRaw;                             // lo que suena ahora
    e.measuredBeforeBroad = normalised (broadTotal, maxLag);

    // Coherencia de cada golpe por separado (con el mejor giro de ese golpe): alta en cada uno pero distinta entre ellos
    // es un bajo cuya fase cambia de golpe a golpe (notas distintas, oscilador libre). Eso lo corrige Adaptive, no Auto.
    {
        double sum = 0.0;
        int counted = 0;
        for (const auto& c : low)
            if (c.envelope[(size_t) maxLag] > 1.0e-30)
            {
                sum += std::min (1.0, 2.0 * std::hypot (c.sum[(size_t) maxLag], c.quadrature[(size_t) maxLag]) / c.envelope[(size_t) maxLag]);
                ++counted;
            }
        e.perHitCoherence = counted > 0 ? sum / counted : 0.0;
    }

    // --- Relación temporal: un pico alto, sin rivales cerca de su altura, y el mismo en (casi) todos los golpes.
    //     Primero en banda ancha (el mismo sonido); si no, en graves con un criterio más estricto (el mismo sonido filtrado).
    struct TimePeak { bool defined = false; int index = 0; double height = 0.0, rival = 0.0; };
    const auto findPeak = [&] (const HitCorrelation& all, const std::vector<HitCorrelation>& per, double minHeight, double maxRival)
    {
        TimePeak t;
        for (int m = 0; m < lags; ++m)
            if (std::abs (normalised (all, m)) > std::abs (normalised (all, t.index)))
                t.index = m;
        t.height = std::abs (normalised (all, t.index));
        // Rivales: otros máximos locales separados del pico más de 1,4 ms (en graves, un cuarto de onda de 180 Hz).
        const int guard = (int) std::lround (0.0014 * rate);
        for (int m = 1; m + 1 < lags; ++m)
        {
            const double v = std::abs (normalised (all, m));
            if (std::abs (m - t.index) > guard && v >= std::abs (normalised (all, m - 1)) && v >= std::abs (normalised (all, m + 1)))
                t.rival = std::max (t.rival, v);
        }
        int agreeing = 0;
        for (const auto& c : per)
        {
            int best = 0;
            for (int m = 0; m < lags; ++m)
                if (std::abs (normalised (c, m)) > std::abs (normalised (c, best)))
                    best = m;
            agreeing += std::abs (best - t.index) <= (int) std::lround (0.0005 * rate) ? 1 : 0;
        }
        t.defined = t.height >= minHeight && t.rival <= maxRival * t.height && agreeing * 4 >= (int) per.size() * 3
                    && t.index > 0 && t.index + 1 < lags;
        return t;
    };
    const auto broadPeak = findPeak (broadTotal, broad, timePeak, timeRival);
    const auto lowPeak = findPeak (lowTotal, low, lowTimePeak, lowTimeRival);
    e.broadbandPeak = broadPeak.height;
    e.lowPeak = lowPeak.height;
    e.timeFromBroadband = broadPeak.defined;
    e.timeDefined = broadPeak.defined || lowPeak.defined;
    const auto& timePeakUsed = broadPeak.defined ? broadPeak : lowPeak;
    const auto& timeCorrelation = broadPeak.defined ? broadTotal : lowTotal;
    const int peakIndex = timePeakUsed.index;
    if (e.timeDefined)
    {
        const double offset = parabolaOffset (std::abs (normalised (timeCorrelation, peakIndex - 1)), timePeakUsed.height,
                                              std::abs (normalised (timeCorrelation, peakIndex + 1)));
        e.lagMs = currentDelayMs + msOf (maxLag - (peakIndex + offset));    // Delay total que haría falta
        e.bassLate = e.lagMs < -0.25;
    }

    // --- La propuesta, sobre la coherencia en graves y(m) = polaridad · correlación normalizada (m = L - cambio de Delay).
    int chosen = maxLag;
    double polarity = 1.0;
    bool refine = false;
    if (e.timeDefined && ! e.bassLate)
    {
        // El cambio y la polaridad que dice el pico; el punto fino, en graves (curva suave).
        polarity = normalised (timeCorrelation, peakIndex) < 0.0 ? -1.0 : 1.0;
        chosen = std::clamp (peakIndex, lowestM, highestM);
        refine = chosen > lowestM && chosen < highestM;
    }
    else
    {
        // Sin retardo definido (o con el bajo tarde): la mejor suma en graves, pagando cada milisegundo que cambie el Delay.
        double bestScore = -1.0e9;
        for (int m = lowestM; m <= highestM; ++m)
            for (const double p : { 1.0, -1.0 })
            {
                const double score = p * phase (lowTotal, m) - delayCostPerMs * std::abs (msOf (maxLag - m));
                if (score > bestScore + 1.0e-12)
                {
                    bestScore = score;
                    chosen = m;
                    polarity = p;
                }
            }
        refine = chosen != maxLag && chosen > lowestM && chosen < highestM;
    }
    const bool timeMode = e.timeDefined && ! e.bassLate;
    const auto score = [&] (int m) { return polarity * phase (lowTotal, m) - (timeMode ? 0.0 : delayCostPerMs * std::abs (msOf (maxLag - m))); };
    double position = chosen;
    if (refine)
        position = std::clamp (chosen + parabolaOffset (score (chosen - 1), score (chosen), score (chosen + 1)), (double) lowestM, (double) highestM);
    const auto interpolate = [&] (const HitCorrelation& c, double at, bool usePhase)
    {
        const int below = std::clamp ((int) std::floor (at), 0, lags - 2);
        const double fraction = std::clamp (at - below, 0.0, 1.0);
        const auto value = [&] (int m) { return usePhase ? phase (c, m) : normalised (c, m); };
        return polarity * (value (below) * (1.0 - fraction) + value (below + 1) * fraction);
    };
    e.predicted = interpolate (lowTotal, position, true);
    e.predictedBroad = interpolate (broadTotal, position, false);
    e.delayMs = std::clamp (currentDelayMs + msOf (maxLag - position), 0.0, maxLagMs);
    e.invert = currentInvert != (polarity < 0.0);

    if (e.hits >= 2)
    {
        double signedSum = 0.0, magnitude = 0.0;
        for (const auto& c : low)
        {
            signedSum += polarity * c.sum[(size_t) chosen];
            magnitude += std::abs (c.sum[(size_t) chosen]);
        }
        e.consistency = magnitude > 0.0 ? signedSum / magnitude : 0.0;
    }

    if (e.predicted < minCoherence)
        e.status = AlignStatus::noRelation;
    else if (e.consistency < 0.5)
        e.status = AlignStatus::inconsistent;
    else if (e.broadbandDecides() ? e.predictedBroad < e.measuredBeforeBroad + minImprovementBroad
                                  : e.predicted < e.measuredBefore + minImprovement)
        // No hay nada mejor que aplicar; pero si lo que suena es flojo, no es que «ya sumen bien»: no hay relación fija.
        e.status = e.broadbandDecides() || e.measuredBefore >= alreadyGood ? AlignStatus::alreadyAligned : AlignStatus::noRelation;
    else
        e.status = AlignStatus::ok;
    // Si un ajuste fijo no aporta y cada golpe sí tiene relación (con su propio giro), el bajo cambia de fase de golpe a golpe:
    // no es que «ya sumen» ni que no haya relación, es trabajo de Adaptive.
    e.adaptiveWouldHelp = e.hits >= 2 && e.perHitCoherence >= perHitVaries && e.predicted < 0.75 * e.perHitCoherence;
    if (e.status != AlignStatus::ok && ! e.broadbandDecides() && e.adaptiveWouldHelp)
        e.status = AlignStatus::variesPerHit;
    return e;
}
}
