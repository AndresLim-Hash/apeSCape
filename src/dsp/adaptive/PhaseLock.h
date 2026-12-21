// Phase lock (parte de Adaptive): mientras suena el kick, el subgrave del bajo (por debajo de ~100 Hz) sigue la fase del kick
// muestra a muestra, es decir, suena a la frecuencia del kick; al acabar el golpe se queda con el giro que tenga (entre golpes
// el tono no cambia). Antes de cada golpe gira el subgrave hasta la fase con la que arranca el kick, como Adaptive.
//
// Con notas distintas en kick y bajo, ningún giro fijo los tiene en fase todo el golpe (su diferencia de fase gira sin parar):
// estar en fase de verdad exige cambiar la frecuencia del subgrave mientras suena el kick. Ese cambio de tono es el precio.
// Es un interruptor, no una cantidad: seguir al kick «a medias» no mantiene la fase (medido: al 50 % queda peor que Adaptive).
//
// Cómo, sin error de fase: kick y bajo (la rama I de la red de fase, que es lo que sale) se diezman a ~3 kHz con un FIR de fase
// lineal y de ahí se sacan sus analíticas con FIR simétricos de ±25 ms (kick: 20-160 Hz; subgrave del bajo: 20-100 Hz). Se
// interpolan a la frecuencia de audio. Todo eso llega con ~27 ms de retraso, que salen de la latencia de Adaptive (con el
// enganche puesto, Adaptive mira al menos requiredLookaheadMs). Como la analítica del subgrave es de fase cero, el resto del
// bajo es exactamente lo que queda: girar el subgrave no deja restos de la fundamental sin girar.
// Diseño y medidas: docs/13-auto-align.md (sección 7) y research/measurements/phase_lock_*.txt.
//
// Hilo de audio: prepare() reserva toda la memoria; push(), step() y sub() no reservan ni bloquean.
#pragma once

#include "../core/Biquad.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <cstdint>
#include <limits>
#include <vector>

namespace ape
{
class PhaseLock
{
public:
    static constexpr int maxChannels = 2;
    static constexpr double subHz = 100.0;            // banda del bajo que se engancha
    static constexpr double kickHz = 160.0;           // banda del kick de la que se lee la fase
    static constexpr double lowHz = 20.0;
    static constexpr double analysisMs = 25.0;        // media longitud de los FIR analíticos
    static constexpr double preMs = 20.0;             // antes del golpe gira hasta la fase de arranque
    static constexpr double peekMs = 3.0;             // fase de arranque: la de 3 ms después del ataque
    static constexpr double trackMs = 1.0;            // rapidez del seguimiento
    static constexpr double releaseLevel = 0.1;       // el golpe acaba cuando el kick en graves baja del 10 % de su pico
    static constexpr double maxHitMs = 400.0;
    /** Anticipación mínima de Adaptive con el enganche puesto: análisis (~27 ms) + preparación (23 ms) + el Delay de
        Alineación (hasta 20 ms) + margen. */
    static constexpr double requiredLookaheadMs = 80.0;

    /** maxTimelineDelay: el retardo total más largo con el que se va a llamar a step() y sub(). */
    void prepare (double sampleRate, int maxTimelineDelay)
    {
        fs = sampleRate;
        factor = std::max (1, (int) std::lround (fs / 3000.0));
        const double fd = fs / factor;

        // Antialias de fase lineal (Blackman): plano hasta 200 Hz y nada de lo que se doblaría sobre 0..200 Hz.
        aaHalf = (int) std::ceil (2.75 * fs / 2600.0);
        aa.assign ((size_t) (2 * aaHalf + 1), 0.0);
        const double fc = 1500.0 / fs;
        double sum = 0.0;
        for (int m = -aaHalf; m <= aaHalf; ++m)
        {
            const double x = (double) m / (aaHalf + 1.0);
            const double w = 0.42 + 0.5 * std::cos (pi * x) + 0.08 * std::cos (2.0 * pi * x);
            const double s = m == 0 ? 2.0 * fc : std::sin (2.0 * pi * fc * m) / (pi * m);
            aa[(size_t) (m + aaHalf)] = s * w;
            sum += s * w;
        }
        for (auto& v : aa)
            v /= sum;

        bandHalf = (int) std::lround (analysisMs * 0.001 * fd);
        makeBand (kickBand, fd, kickHz);
        makeBand (bassBand, fd, subHz);
        latency = aaHalf + bandHalf * factor + factor;

        const size_t rawSize = nextPowerOfTwo ((int) aa.size() + 1), decimatedSize = nextPowerOfTwo ((int) kickBand.size() + 1);
        const size_t ringSize = nextPowerOfTwo (maxTimelineDelay + latency + 4 * factor + 64);
        for (auto* t : { &kick, &bass[0], &bass[1] })
        {
            t->raw.assign (rawSize, 0.0);
            t->decimated.assign (decimatedSize, 0.0);
            t->out.assign (ringSize, {});
        }

        alpha = 1.0 - std::exp (-1.0 / (trackMs * 0.001 * fs));
        fastRelease = std::exp (-1.0 / (0.010 * fs));
        slowCoef = 1.0 - std::exp (-1.0 / (0.060 * fs));
        preSamples = (int) std::lround (preMs * 0.001 * fs);
        peekSamples = (int) std::lround (peekMs * 0.001 * fs);
        minHitSamples = (int) std::lround (0.005 * fs);
        maxHitSamples = (int) std::lround (maxHitMs * 0.001 * fs);
        minGap = (int) std::lround (0.1 * fs);
        reset();
    }

    void reset() noexcept
    {
        for (auto* t : { &kick, &bass[0], &bass[1] })
        {
            std::fill (t->raw.begin(), t->raw.end(), 0.0);
            t->decimatedCount = 0;
            t->hasPrevious = false;
        }
        inputCount = 0;
        phaseCounter = 0;
        newest = -1;
        firstValid = std::numeric_limits<std::int64_t>::max();
        fast = slow = 0.0;
        sinceOnset = minGap;
        onsetCount = onsetHead = 0;
        inHit = false;
        theta = 0.0;
    }

    /** Retardo (muestras) con que llegan las analíticas: sub() y step() necesitan al menos esto por detrás de la entrada. */
    int analysisLatency() const noexcept { return latency; }

    /** Una muestra de entrada: kick (sidechain) y el bajo de cada canal tal como sale de la red de fase (rama I). */
    void push (float kickSample, const double* bassI, int numChannels) noexcept
    {
        const std::int64_t n = inputCount++;
        channels = std::clamp (numChannels, 1, maxChannels);

        // Ataques del kick (envolvente rápida contra lenta): solo para saber cuándo empieza cada golpe.
        const double level = std::abs ((double) kickSample), previousSlow = slow;
        fast = std::max (level, fast * fastRelease);
        slow += slowCoef * (fast - slow);
        if (++sinceOnset > minGap && level > 0.001 && fast > 3.0 * previousSlow + 0.001)
        {
            sinceOnset = 0;
            if (onsetCount < maxOnsets)
            {
                onsets[(size_t) ((onsetHead + onsetCount) % maxOnsets)] = n;
                ++onsetCount;
            }
        }

        kick.raw[index (n, kick.raw)] = kickSample;
        for (int c = 0; c < channels; ++c)
            bass[(size_t) c].raw[index (n, bass[(size_t) c].raw)] = bassI[c];
        if (++phaseCounter < factor)
            return;
        phaseCounter = 0;
        const std::int64_t t = n - aaHalf - (std::int64_t) bandHalf * factor;      // instante (de entrada) de las nuevas muestras
        bool ready = analyse (kick, kickBand, n, t);
        for (int c = 0; c < channels; ++c)
            ready = analyse (bass[(size_t) c], bassBand, n, t) && ready;
        if (ready)
        {
            if (firstValid > t)
                firstValid = t - factor + 1;
            newest = t;
        }
        else
            firstValid = std::numeric_limits<std::int64_t>::max();
    }

    /** Giro del subgrave (radianes) para lo que sale ahora. outputDelay: retardo total del plugin (lo que sale es la entrada
        de hace outputDelay muestras); align: el Delay de Alineación en muestras (se aplica después del giro); sign: -1 con la
        polaridad invertida. */
    double step (int outputDelay, int align, double sign) noexcept
    {
        const std::int64_t now = inputCount - 1 - outputDelay + align;        // instante que suena a la vez que el kick
        const auto relation = [&] (std::int64_t t)
        { return kick.out[index (t, kick.out)] * std::conj (sign * monoSub (t - align)); };
        const auto known = [&] (std::int64_t t) { return t - align >= firstValid && t <= newest; };

        // Golpes ya pasados que no se llegaron a usar (por ejemplo, si faltó anticipación).
        while (onsetCount > 0 && ! inHit && onsets[(size_t) onsetHead] + maxHitSamples < now)
            popOnset();

        if (! inHit && onsetCount > 0 && onsets[(size_t) onsetHead] <= now && known (now))
        {
            popOnset();
            inHit = true;
            hitStart = now;
            peak = 0.0;
            const double d = std::arg (relation (now));
            previousArg = d;
            unwrapped = 0.0;
            startTheta = theta;
            startOffset = std::remainder (d - theta, 2.0 * pi);
        }

        if (inHit)
        {
            if (! known (now))
            {
                inHit = false;
                return theta;
            }
            const auto z = relation (now);
            const double level = std::abs (kick.out[index (now, kick.out)]);
            peak = std::max (peak, level);
            const double d = std::arg (z);
            unwrapped += std::remainder (d - previousArg, 2.0 * pi);
            previousArg = d;
            const double target = startTheta + unwrapped + startOffset;      // = la diferencia de fase kick-bajo, sin saltos
            theta = std::remainder (theta + alpha * std::remainder (target - theta, 2.0 * pi), 2.0 * pi);
            const std::int64_t age = now - hitStart;
            if ((age > minHitSamples && level < releaseLevel * peak) || age > maxHitSamples
                || (onsetCount > 0 && now >= onsets[(size_t) onsetHead] - preSamples))
                inHit = false;
            return theta;
        }

        if (onsetCount > 0)
        {
            const std::int64_t onset = onsets[(size_t) onsetHead], at = onset + peekSamples;
            if (now >= onset - preSamples && now < onset && known (at))
            {
                const double target = std::arg (relation (at));
                theta = std::remainder (theta + std::remainder (target - theta, 2.0 * pi) / (double) (onset - now), 2.0 * pi);
            }
        }
        return theta;
    }

    /** Subgrave analítico del canal c (de la rama I de la red) para lo que sale ahora (entrada de hace outputDelay muestras).
        Su parte real es la parte del bajo que se gira; 0 si aún no se conoce. */
    std::complex<double> sub (int c, int outputDelay) const noexcept
    {
        const std::int64_t t = inputCount - 1 - outputDelay;
        if (t < firstValid || t > newest)
            return {};
        const auto& ring = bass[(size_t) std::clamp (c, 0, channels - 1)].out;
        return ring[index (t, ring)];
    }

    double angle() const noexcept { return theta; }
    void setAngle (double radians) noexcept { theta = radians; }

private:
    static constexpr int maxOnsets = 16;

    struct Track
    {
        std::vector<double> raw, decimated;
        std::vector<std::complex<double>> out;     // analítica a la frecuencia de audio, por instante de entrada
        std::int64_t decimatedCount = 0, previousTime = 0;
        std::complex<double> previous;
        bool hasPrevious = false;
    };

    template <typename Vector>
    static size_t index (std::int64_t i, const Vector& v) noexcept { return (size_t) (i & (std::int64_t) (v.size() - 1)); }

    static size_t nextPowerOfTwo (int n)
    {
        size_t size = 1;
        while ((int) size < n)
            size <<= 1;
        return size;
    }

    void makeBand (std::vector<std::complex<double>>& band, double fd, double hi)
    {
        band.assign ((size_t) (2 * bandHalf + 1), {});
        for (int m = -bandHalf; m <= bandHalf; ++m)
        {
            const double w = 0.5 + 0.5 * std::cos (pi * m / (bandHalf + 1.0));
            const std::complex<double> v = m == 0 ? std::complex<double> (2.0 * (hi - lowHz) / fd, 0.0)
                                                  : (std::polar (1.0, 2.0 * pi * hi * m / fd) - std::polar (1.0, 2.0 * pi * lowHz * m / fd))
                                                        / std::complex<double> (0.0, pi * m);
            // K(j) = suma de h[m] x[j - m]; con j = la última diezmada - bandHalf, h[m] multiplica a la de hace bandHalf + m
            band[(size_t) (bandHalf + m)] = w * v;
        }
    }

    /** Una muestra diezmada más de la pista y, si ya hay bastantes, su analítica en el instante t, interpolada desde la anterior. */
    bool analyse (Track& track, const std::vector<std::complex<double>>& band, std::int64_t n, std::int64_t t) noexcept
    {
        double y = 0.0;
        for (size_t k = 0; k < aa.size(); ++k)
            y += aa[k] * track.raw[index (n - (std::int64_t) k, track.raw)];
        track.decimated[index (track.decimatedCount, track.decimated)] = y;
        ++track.decimatedCount;
        if (track.decimatedCount < (std::int64_t) band.size())
            return false;
        std::complex<double> value;
        const std::int64_t last = track.decimatedCount - 1;
        for (size_t m = 0; m < band.size(); ++m)
            value += band[m] * track.decimated[index (last - (std::int64_t) m, track.decimated)];
        const bool continuous = track.hasPrevious && t - track.previousTime == factor;
        if (continuous)
            for (std::int64_t tt = track.previousTime + 1; tt <= t; ++tt)
            {
                const double u = (double) (tt - track.previousTime) / factor;
                track.out[index (tt, track.out)] = track.previous + u * (value - track.previous);
            }
        track.previous = value;
        track.previousTime = t;
        track.hasPrevious = true;
        return continuous;
    }

    std::complex<double> monoSub (std::int64_t t) const noexcept
    {
        std::complex<double> s;
        for (int c = 0; c < channels; ++c)
            s += bass[(size_t) c].out[index (t, bass[(size_t) c].out)];
        return s / (double) channels;
    }

    void popOnset() noexcept
    {
        onsetHead = (onsetHead + 1) % maxOnsets;
        --onsetCount;
    }

    double fs = 48000.0, alpha = 0.0, fastRelease = 0.0, slowCoef = 0.0;
    int factor = 16, aaHalf = 0, bandHalf = 0, latency = 0, preSamples = 0, peekSamples = 0, minHitSamples = 0, maxHitSamples = 0, minGap = 0;
    int channels = 1;
    std::vector<double> aa;
    std::vector<std::complex<double>> kickBand, bassBand;
    Track kick;
    std::array<Track, maxChannels> bass;

    std::int64_t inputCount = 0, newest = -1, firstValid = 0, hitStart = 0;
    int phaseCounter = 0;

    double fast = 0.0, slow = 0.0;
    int sinceOnset = 0;
    std::array<std::int64_t, maxOnsets> onsets {};
    int onsetCount = 0, onsetHead = 0;

    bool inHit = false;
    double peak = 0.0, theta = 0.0, previousArg = 0.0, unwrapped = 0.0, startTheta = 0.0, startOffset = 0.0;
};
}
