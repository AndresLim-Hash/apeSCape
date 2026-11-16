// Output Ceiling: último paso de la cadena. Tres modos independientes, los dos canales enlazados.
//
//  Limitador : mira `lookahead` hacia delante, baja la ganancia en rampa antes de cada pico y la recupera después.
//              No deja pasar ninguna muestra por encima del techo. Latencia = lookahead (0 a 5 ms).
//  Clip suave: intacto por debajo de la rodilla; por encima redondea hacia el techo sin llegar a superarlo.
//  Clip duro : recorta en el techo.
//
// Los dos clips pueden trabajar con sobremuestreo x4 (menos aliasing, 32 muestras de latencia) o sin él (latencia 0).
#pragma once

#include "../core/Biquad.h"

#include <array>
#include <vector>

namespace ape
{
enum class CeilingMode { off = 0, limiter, softClip, hardClip };

struct CeilingParams
{
    CeilingMode mode = CeilingMode::off;
    float ceilingDb = 0.0f;          // -12..0 dBFS
    float softness = 0.5f;           // clip suave: 0 = rodilla alta (casi duro), 1 = rodilla baja (muy redondo)
    float lookaheadMs = 3.0f;        // limitador: 0..5
    float releaseMs = 80.0f;         // limitador: 10..500
    bool oversample = false;         // clips: sobremuestreo x4
};

/** Sobremuestreo x4 con filtros FIR de fase lineal (seno cardinal con ventana de Kaiser).
    El clip con antialiasing retrasa media muestra de la frecuencia alta y atenúa un poco los agudos; los dos filtros
    están dimensionados para absorberlo: el de subida tiene 126 coeficientes (retardo 62,5), el de bajada 131 (retardo 65)
    e incluye la corrección de agudos. En total 62,5 + 0,5 + 65 = 128 muestras altas = 32 muestras exactas. */
class Oversampler4
{
public:
    static constexpr int factor = 4, upTaps = 126, taps = 131, latency = 32;

    void prepare() noexcept
    {
        const double cutoff = 0.46 / factor;                      // corte en 0,46 fs original, en ciclos por muestra a x4
        design (hUp.data(), upTaps, cutoff);

        // Bajada: el mismo paso bajo (129) convolucionado con [-1/8, 5/4, -1/8], que deshace la caída de agudos del
        // promedio de dos muestras que hace el clip con antialiasing.
        std::array<double, taps - 2> base {};
        design (base.data(), taps - 2, cutoff);
        h.fill (0.0);
        for (int n = 0; n < taps - 2; ++n)
        {
            h[(size_t) n] += -0.125 * base[(size_t) n];
            h[(size_t) n + 1] += 1.25 * base[(size_t) n];
            h[(size_t) n + 2] += -0.125 * base[(size_t) n];
        }

        // Coeficientes de subida repartidos por fase (uno de cada cuatro), ya con la ganancia x4.
        for (int p = 0; p < factor; ++p)
            for (int k = 0; k < upLength; ++k)
                phase[(size_t) p][(size_t) k] = p + factor * k < upTaps ? hUp[(size_t) (p + factor * k)] * factor : 0.0;
        reset();
    }

    void reset() noexcept
    {
        upHistory.fill (0.0);
        downHistory.fill (0.0);
        upIndex = downIndex = 0;
    }

    // Los historiales se guardan duplicados y se escriben hacia atrás: así las muestras de la más reciente a la más
    // antigua quedan seguidas en memoria y cada filtro es un producto escalar sin saltos.

    /** Una muestra de entrada -> cuatro a la frecuencia alta. */
    void up (double x, double* out) noexcept
    {
        upIndex = upIndex == 0 ? upLength - 1 : upIndex - 1;
        upHistory[(size_t) upIndex] = upHistory[(size_t) (upIndex + upLength)] = x;
        for (int p = 0; p < factor; ++p)
            out[p] = dot (phase[(size_t) p].data(), upHistory.data() + upIndex, upLength);
    }

    /** Cuatro muestras a la frecuencia alta -> una. */
    double down (const double* in) noexcept
    {
        // La salida se calcula alineada con la primera de las cuatro muestras: así subir y bajar suman 32 muestras justas.
        double acc = 0.0;
        for (int p = 0; p < factor; ++p)
        {
            downIndex = downIndex == 0 ? taps - 1 : downIndex - 1;
            downHistory[(size_t) downIndex] = downHistory[(size_t) (downIndex + taps)] = in[p];
            if (p == 0)
                acc = dot (h.data(), downHistory.data() + downIndex, taps);
        }
        return acc;
    }

private:
    static double dot (const double* a, const double* b, int length) noexcept
    {
        double s0 = 0.0, s1 = 0.0, s2 = 0.0, s3 = 0.0;      // cuatro acumuladores: el compilador puede vectorizarlo
        int n = 0;
        for (; n + 3 < length; n += 4)
        {
            s0 += a[n] * b[n];
            s1 += a[n + 1] * b[n + 1];
            s2 += a[n + 2] * b[n + 2];
            s3 += a[n + 3] * b[n + 3];
        }
        for (; n < length; ++n)
            s0 += a[n] * b[n];
        return (s0 + s1) + (s2 + s3);
    }

    static double bessel0 (double x) noexcept
    {
        double sum = 1.0, term = 1.0;
        for (int k = 1; k < 40; ++k)
        {
            term *= (x / (2.0 * k)) * (x / (2.0 * k));
            sum += term;
        }
        return sum;
    }

    static void design (double* out, int length, double cutoff) noexcept
    {
        const double beta = 8.0;
        double sum = 0.0;
        for (int n = 0; n < length; ++n)
        {
            const double m = n - (length - 1) * 0.5, r = 2.0 * n / (length - 1) - 1.0;
            const double sinc = std::abs (m) < 1.0e-9 ? 2.0 * cutoff : std::sin (2.0 * pi * cutoff * m) / (pi * m);
            out[n] = sinc * bessel0 (beta * std::sqrt (std::max (0.0, 1.0 - r * r))) / bessel0 (beta);
            sum += out[n];
        }
        for (int n = 0; n < length; ++n)
            out[n] /= sum;
    }

    static constexpr int upLength = (upTaps + factor - 1) / factor;   // 32
    std::array<double, upTaps> hUp {};
    std::array<double, taps> h {};
    std::array<std::array<double, upLength>, factor> phase {};
    std::array<double, 2 * upLength> upHistory {};
    std::array<double, 2 * taps> downHistory {};
    int upIndex = 0, downIndex = 0;
};

class Ceiling
{
public:
    static constexpr double maxLookaheadMs = 5.0;

    void prepare (double newSampleRate)
    {
        sampleRate = newSampleRate;
        const size_t capacity = (size_t) (maxLookaheadMs * 0.001 * sampleRate) + 2;
        for (auto& d : delay)
            d.assign (capacity, 0.0f);
        required.assign (capacity, 1.0f);
        smoothing.assign (capacity, 1.0f);
        for (auto& o : oversampler)
            o.prepare();
        resetState();
    }

    int latencySamples (const CeilingParams& p) const noexcept
    {
        if (p.mode == CeilingMode::limiter)
            return lookaheadSamples (p);
        if ((p.mode == CeilingMode::softClip || p.mode == CeilingMode::hardClip) && p.oversample)
            return Oversampler4::latency;
        return 0;
    }

    /** Reducción de ganancia más fuerte desde la última lectura, en dB (0 = no ha actuado). Para el indicador de clipping. */
    float readReductionDb() noexcept
    {
        const float value = worstGain;
        worstGain = 1.0f;
        return 20.0f * std::log10 (std::max (value, 1.0e-6f));
    }

    /** Procesa una muestra de hasta dos canales, en el sitio. */
    void process (float* samples, int numChannels, const CeilingParams& p) noexcept
    {
        if (p.mode != lastMode || p.oversample != lastOversample)
        {
            lastMode = p.mode;
            lastOversample = p.oversample;
            resetState();
        }
        if (p.mode == CeilingMode::off)
            return;

        const float ceiling = std::pow (10.0f, std::clamp (p.ceilingDb, -12.0f, 0.0f) / 20.0f);
        if (p.mode == CeilingMode::limiter)
        {
            limit (samples, numChannels, p, ceiling);
            return;
        }

        const bool soft = p.mode == CeilingMode::softClip;
        const float knee = soft ? 0.9f - 0.6f * std::clamp (p.softness, 0.0f, 1.0f) : 1.0f;
        for (int c = 0; c < numChannels; ++c)
        {
            const float in = samples[c];
            float out;
            if (p.oversample)
            {
                double high[Oversampler4::factor];
                oversampler[(size_t) c].up (in, high);
                // Una señal limitada en banda rebasa por fuerza el nivel al que se recortó (hasta 0,6 dB con un recorte
                // fuerte). Para que el techo se cumpla sin volver a recortar (y a crear aliasing), se recorta 0,6 dB más
                // abajo; el recorte final solo es una red de seguridad que casi nunca actúa.
                const float inner = ceiling * 0.933f;
                for (auto& v : high)
                    v = shapeAntialiased (v, inner, knee, soft, c);
                out = std::clamp ((float) oversampler[(size_t) c].down (high), -ceiling, ceiling);
            }
            else
                out = shape (in, ceiling, knee, soft);

            // Para el indicador: cuánto ha bajado esta muestra (con sobremuestreo la salida va retrasada, se estima con el techo).
            const float level = std::abs (in);
            if (p.oversample)
                worstGain = level > ceiling ? std::min (worstGain, ceiling / level) : worstGain;
            else if (level > 1.0e-9f)
                worstGain = std::min (worstGain, std::abs (out) / level);
            samples[c] = out;
        }
    }

private:
    /** Curva del clip: recta hasta la rodilla y tangente hiperbólica hasta el techo (valor y pendiente continuos). */
    static float shape (float x, float ceiling, float knee, bool soft) noexcept
    {
        if (! soft)
            return std::clamp (x, -ceiling, ceiling);
        const float level = std::abs (x) / ceiling;
        if (level <= knee)
            return x;
        const float curved = knee + (1.0f - knee) * std::tanh ((level - knee) / (1.0f - knee));
        return std::copysign (curved * ceiling, x);
    }

    /** Integral de la curva del clip (función par). */
    static double shapeIntegral (double x, double ceiling, double knee, bool soft) noexcept
    {
        const double u = std::abs (x) / ceiling;
        double f;
        if (! soft)
            f = u <= 1.0 ? 0.5 * u * u : u - 0.5;
        else if (u <= knee)
            f = 0.5 * u * u;
        else
        {
            const double w = 1.0 - knee, t = (u - knee) / w;
            f = 0.5 * knee * knee + knee * (u - knee) + w * w * (t + std::log1p (std::exp (-2.0 * t)) - 0.69314718055994531);   // ln cosh(t)
        }
        return f * ceiling * ceiling;
    }

    /** Clip con antialiasing por antiderivada (primer orden): en lugar de evaluar la curva en cada muestra, promedia
        la curva a lo largo del tramo entre dos muestras seguidas. Reduce mucho el aliasing de las esquinas del recorte.
        Solo se usa con sobremuestreo, porque retrasa media muestra de la frecuencia alta. */
    double shapeAntialiased (double x, float ceiling, float knee, bool soft, int channel) noexcept
    {
        const double integral = shapeIntegral (x, ceiling, knee, soft), step = x - previousInput[channel];
        const double out = std::abs (step) > 1.0e-6 ? (integral - previousIntegral[channel]) / step
                                                    : (double) shape ((float) (0.5 * (x + previousInput[channel])), ceiling, knee, soft);
        previousInput[channel] = x;
        previousIntegral[channel] = integral;
        return out;
    }

    int lookaheadSamples (const CeilingParams& p) const noexcept
    {
        return (int) std::lround (std::clamp ((double) p.lookaheadMs, 0.0, maxLookaheadMs) * 0.001 * sampleRate);
    }

    void limit (float* samples, int numChannels, const CeilingParams& p, float ceiling) noexcept
    {
        const int look = lookaheadSamples (p), capacity = (int) required.size(), window = look + 1;
        if (look != lastLook)
        {
            lastLook = look;
            resetState();
        }

        float peak = 0.0f;
        for (int c = 0; c < numChannels; ++c)
            peak = std::max (peak, std::abs (samples[c]));
        const float need = peak > ceiling ? ceiling / peak : 1.0f;

        // 1. Mínimo de la ganancia necesaria en las últimas `window` muestras: el pico manda desde que se ve hasta que sale.
        required[(size_t) index] = need;
        if (need <= heldMin)
        {
            heldMin = need;
            heldAge = 0;
        }
        else if (++heldAge >= window)
        {
            heldMin = 1.0f;
            for (int n = 0, i = index; n < window; ++n)
            {
                if (required[(size_t) i] < heldMin)                 // a igualdad se queda con el más reciente, que dura más
                {
                    heldMin = required[(size_t) i];
                    heldAge = n;
                }
                if (--i < 0)
                    i = capacity - 1;
            }
        }

        // 2. Recuperación exponencial hacia 1; la bajada es inmediata aquí y se suaviza en el paso 3.
        const float releaseCoef = (float) (1.0 - std::exp (-1.0 / (std::max (1.0f, p.releaseMs) * 0.001 * sampleRate)));
        envelope = std::min (heldMin, envelope + (1.0f - envelope) * releaseCoef);

        // 3. Media móvil de `window` muestras: convierte el escalón en una rampa que termina justo cuando llega el pico.
        runningSum += (double) envelope - (double) smoothing[(size_t) ((index - window + capacity * 2) % capacity)];
        smoothing[(size_t) index] = envelope;
        if (++sinceResync >= 4096)                                    // la suma acumulada se rehace cada cierto tiempo
        {
            sinceResync = 0;
            runningSum = 0.0;
            for (int n = 0, i = index; n < window; ++n)
            {
                runningSum += smoothing[(size_t) i];
                if (--i < 0)
                    i = capacity - 1;
            }
        }
        const float gain = look > 0 ? (float) (runningSum / window) : envelope;
        worstGain = std::min (worstGain, gain);

        for (int c = 0; c < numChannels; ++c)
        {
            auto& line = delay[(size_t) c];
            line[(size_t) index] = samples[c];
            const float delayed = line[(size_t) ((index - look + capacity) % capacity)];
            samples[c] = std::clamp (delayed * gain, -ceiling, ceiling);   // red de seguridad: nunca por encima del techo
        }
        if (++index >= capacity)
            index = 0;
    }

    void resetState() noexcept
    {
        for (auto& d : delay)
            std::fill (d.begin(), d.end(), 0.0f);
        std::fill (required.begin(), required.end(), 1.0f);
        std::fill (smoothing.begin(), smoothing.end(), 1.0f);
        for (auto& o : oversampler)
            o.reset();
        index = 0;
        previousInput[0] = previousInput[1] = previousIntegral[0] = previousIntegral[1] = 0.0;
        heldMin = envelope = 1.0f;
        heldAge = 0;
        sinceResync = 0;
        runningSum = (double) (lastLook + 1);
    }

    double sampleRate = 48000.0, runningSum = 1.0, previousInput[2] = {}, previousIntegral[2] = {};
    std::array<std::vector<float>, 2> delay;
    std::vector<float> required, smoothing;
    std::array<Oversampler4, 2> oversampler;
    CeilingMode lastMode = CeilingMode::off;
    bool lastOversample = false;
    int index = 0, heldAge = 0, lastLook = 0, sinceResync = 0;
    float heldMin = 1.0f, envelope = 1.0f, worstGain = 1.0f;
};
}
