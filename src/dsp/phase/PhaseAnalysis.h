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
    double measuredBefore = 0.0;    // coherencia en graves del bajo tal como sale ahora del plugin (antes de cambiar nada)
    double predictedBroad = 0.0, measuredBeforeBroad = 0.0;   // lo mismo en banda ancha (cuenta cuando timeDefined)

    /** La medida que decide y con la que se comprueba: banda ancha si las señales comparten forma de onda, graves si no. */
    bool broadbandDecides() const noexcept { return timeDefined && timeFromBroadband && ! bassLate; }
};

namespace analysis
{
inline constexpr double windowBeforeMs = 2.0, windowMs = 150.0, maxLagMs = 20.0;
inline constexpr double minLevel = 1.0e-3;                 // -60 dBFS RMS en graves
inline constexpr double minCoherence = 0.2;                // por debajo, sumar «mejor» es inapreciable
inline constexpr double minImprovement = 0.05;            // en graves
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
    double kickEnergy = 0.0;
};

inline HitCorrelation correlate (const std::vector<double>& kick, const std::vector<double>& bass, int windowStart, int windowLength, int maxLag)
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

/** Coherencia en graves, sin desfase, entre el kick y el bajo grabados (+1 suman, -1 se cancelan). Es la medida con
    la que se comparan el antes y el después. Devuelve false si no hay golpes o no hay señal. */
inline bool measureCoherence (const AlignCapture& capture, double& coherence, analysis::Band band = analysis::Band::low)
{
    using namespace analysis;
    const double rate = capture.rate();
    const int start = capture.onsetIndex() - (int) std::lround (windowBeforeMs * 0.001 * rate);
    const int length = (int) std::lround (windowMs * 0.001 * rate);
    double kb = 0.0, kk = 0.0, bb = 0.0;
    for (int h = 0; h < capture.hitCount(); ++h)
    {
        const auto k = filtered (capture.kickHit (h), rate, band), b = filtered (capture.bassHit (h), rate, band);
        for (int i = start; i < start + length; ++i)
        {
            kb += k[(size_t) i] * b[(size_t) i];
            kk += k[(size_t) i] * k[(size_t) i];
            bb += b[(size_t) i] * b[(size_t) i];
        }
    }
    if (kk * bb < 1.0e-20)
        return false;
    coherence = kb / std::sqrt (kk * bb);
    return true;
}

/** Analiza los golpes grabados a la entrada del plugin (`raw`: kick y bajo sin procesar) y propone el Delay y la
    polaridad del bajo que lo hacen sumar mejor con el kick. `processed` son los mismos golpes a la salida de la
    alineación actual (para medir el «antes»); si no tiene golpes, el antes se calcula con `currentDelayMs` y
    `currentInvert`. La propuesta es absoluta (sustituye a lo que haya) y supone el giro de Fase a 0. */
inline AlignEstimate estimateAlignment (const AlignCapture& raw, const AlignCapture& processed, double currentDelayMs, bool currentInvert)
{
    using namespace analysis;
    AlignEstimate e;
    e.hits = raw.hitCount();
    if (e.hits == 0)
    {
        e.status = AlignStatus::noKick;
        return e;
    }

    const double rate = raw.rate();
    const int start = raw.onsetIndex() - (int) std::lround (windowBeforeMs * 0.001 * rate);
    const int length = (int) std::lround (windowMs * 0.001 * rate);
    const int maxLag = (int) std::lround (maxLagMs * 0.001 * rate);
    const int lags = 2 * maxLag + 1;
    const auto msOf = [rate] (double samples) { return 1000.0 * samples / rate; };

    // --- Correlaciones de cada golpe, en graves y en banda ancha, y su suma.
    std::vector<HitCorrelation> low, broad;
    for (int h = 0; h < e.hits; ++h)
    {
        low.push_back (correlate (filtered (raw.kickHit (h), rate, Band::low), filtered (raw.bassHit (h), rate, Band::low), start, length, maxLag));
        broad.push_back (correlate (filtered (raw.kickHit (h), rate, Band::broad), filtered (raw.bassHit (h), rate, Band::broad), start, length, maxLag));
    }
    const auto total = [lags] (const std::vector<HitCorrelation>& per)
    {
        HitCorrelation t;
        t.sum.assign ((size_t) lags, 0.0);
        t.quadrature.assign ((size_t) lags, 0.0);
        t.bassEnergy.assign ((size_t) lags, 0.0);
        for (const auto& c : per)
        {
            t.kickEnergy += c.kickEnergy;
            for (int m = 0; m < lags; ++m)
            {
                t.sum[(size_t) m] += c.sum[(size_t) m];
                t.quadrature[(size_t) m] += c.quadrature[(size_t) m];
                t.bassEnergy[(size_t) m] += c.bassEnergy[(size_t) m];
            }
        }
        return t;
    };
    const auto lowTotal = total (low), broadTotal = total (broad);
    const auto normalised = [] (const HitCorrelation& c, int m)
    {
        const double energy = c.kickEnergy * c.bassEnergy[(size_t) m];
        return energy > 1.0e-30 ? c.sum[(size_t) m] / std::sqrt (energy) : 0.0;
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
    e.lowCoherenceRaw = normalised (lowTotal, maxLag);
    e.lowPhaseDegrees = std::atan2 (lowTotal.quadrature[(size_t) maxLag], lowTotal.sum[(size_t) maxLag]) * 180.0 / pi;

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
        // Rivales: otros máximos locales separados del pico más de 1 ms (en graves, más de un cuarto de onda de 180 Hz).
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
        e.lagMs = msOf (maxLag - (peakIndex + offset));
        e.bassLate = e.lagMs < -0.25;
    }

    // --- La propuesta, sobre la coherencia en graves y(m) = polaridad · correlación normalizada (m = L - retardo).
    int chosen = maxLag;
    double polarity = 1.0;
    bool refine = false;
    if (e.timeDefined && ! e.bassLate)
    {
        // El retardo y la polaridad que dice el pico; el punto fino, en graves (curva suave).
        polarity = normalised (timeCorrelation, peakIndex) < 0.0 ? -1.0 : 1.0;
        chosen = std::min (peakIndex, maxLag);
        refine = chosen < maxLag;
    }
    else
    {
        // Sin retardo definido (o con el bajo tarde): la mejor suma en graves, pagando cada milisegundo de retardo.
        double bestScore = -1.0e9;
        for (int m = 0; m <= maxLag; ++m)
            for (const double p : { 1.0, -1.0 })
            {
                const double score = p * normalised (lowTotal, m) - delayCostPerMs * msOf (maxLag - m);
                if (score > bestScore + 1.0e-12)
                {
                    bestScore = score;
                    chosen = m;
                    polarity = p;
                }
            }
        refine = chosen > 0 && chosen < maxLag;
    }
    const auto score = [&] (int m) { return polarity * normalised (lowTotal, m) - (e.timeDefined && ! e.bassLate ? 0.0 : delayCostPerMs * msOf (maxLag - m)); };
    double position = chosen;
    if (refine)
        position = std::min ((double) maxLag, chosen + parabolaOffset (score (chosen - 1), score (chosen), score (chosen + 1)));
    {
        const int below = (int) std::floor (position);
        const double fraction = position - below;
        const double y0 = polarity * normalised (lowTotal, below), y1 = below + 1 < lags ? polarity * normalised (lowTotal, below + 1) : y0;
        e.predicted = y0 + fraction * (y1 - y0);
    }
    e.delayMs = std::max (0.0, msOf (maxLag - position));
    e.invert = polarity < 0.0;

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

    // --- Lo de ahora, medido a la salida de la alineación (o calculado si no hay golpes de ahí), en las dos bandas.
    const auto atSetting = [&] (const HitCorrelation& c, double delayMs, bool invert)
    {
        const double position = maxLag - delayMs * 0.001 * rate;
        const int below = std::clamp ((int) std::floor (position), 0, lags - 2);
        const double fraction = std::clamp (position - below, 0.0, 1.0);
        return (invert ? -1.0 : 1.0) * (normalised (c, below) * (1.0 - fraction) + normalised (c, below + 1) * fraction);
    };
    if (! measureCoherence (processed, e.measuredBefore, Band::low) || ! measureCoherence (processed, e.measuredBeforeBroad, Band::broad))
    {
        e.measuredBefore = atSetting (lowTotal, currentDelayMs, currentInvert);
        e.measuredBeforeBroad = atSetting (broadTotal, currentDelayMs, currentInvert);
    }
    e.predictedBroad = atSetting (broadTotal, e.delayMs, e.invert);

    if (e.predicted < minCoherence)
        e.status = AlignStatus::noRelation;
    else if (e.consistency < 0.5)
        e.status = AlignStatus::inconsistent;
    else if (e.broadbandDecides() ? e.predictedBroad < e.measuredBeforeBroad + minImprovementBroad
                                  : e.predicted < e.measuredBefore + minImprovement)
        e.status = AlignStatus::alreadyAligned;
    else
        e.status = AlignStatus::ok;
    return e;
}
}
