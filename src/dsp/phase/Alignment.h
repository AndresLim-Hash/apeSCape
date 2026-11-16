// Alineación entre kick y bajo: retardo con fundido, medidor de correlación y análisis automático.
#pragma once

#include "../core/Biquad.h"

#include <atomic>
#include <vector>

namespace ape
{
/** Retardo entero cuyo valor se puede cambiar en marcha: funde entre la lectura antigua y la nueva en 5 ms,
    sin clics ni cambio de tono. */
class FadingDelay
{
public:
    void prepare (double sampleRate, double maxMs)
    {
        buffer.assign ((size_t) (maxMs * 0.001 * sampleRate) + 4, 0.0f);
        fadeStep = (float) (1.0 / (0.005 * sampleRate));
        writeIndex = 0;
        current = target = 0;
        fade = 1.0f;
    }

    float process (float input, int delaySamples) noexcept
    {
        const int length = (int) buffer.size();
        delaySamples = std::clamp (delaySamples, 0, length - 2);
        if (fade >= 1.0f && delaySamples != target)
        {
            current = target;
            target = delaySamples;
            fade = 0.0f;
        }

        buffer[(size_t) writeIndex] = input;
        const auto read = [&] (int delay) { int i = writeIndex - delay; return buffer[(size_t) (i < 0 ? i + length : i)]; };
        float out = read (target);
        if (fade < 1.0f)
        {
            out = read (current) * (1.0f - fade) + out * fade;
            fade = std::min (1.0f, fade + fadeStep);
        }
        if (++writeIndex == length)
            writeIndex = 0;
        return out;
    }

private:
    std::vector<float> buffer { 0.0f, 0.0f, 0.0f, 0.0f };
    int writeIndex = 0, current = 0, target = 0;
    float fade = 1.0f, fadeStep = 1.0f;
};

/** Correlación entre el kick y el bajo por debajo de 200 Hz: +1 se suman, -1 se cancelan, 0 no hay relación (o silencio). */
class CorrelationMeter
{
public:
    void prepare (double sampleRate) noexcept
    {
        kickFilter.setLowPass2 (sampleRate, 200.0);
        bassFilter.setLowPass2 (sampleRate, 200.0);
        kickFilter.reset();
        bassFilter.reset();
        coef = 1.0 - std::exp (-1.0 / (0.15 * sampleRate));
        xy = xx = yy = 0.0;
    }

    void process (float kick, float bass) noexcept
    {
        const double k = kickFilter.process (kick), b = bassFilter.process (bass);
        xy += coef * (k * b - xy);
        xx += coef * (k * k - xx);
        yy += coef * (b * b - yy);
    }

    float value() const noexcept
    {
        const double energy = xx * yy;
        return energy > 1.0e-14 ? (float) (xy / std::sqrt (energy)) : 0.0f;
    }

private:
    Biquad kickFilter, bassFilter;
    double coef = 0.0, xy = 0.0, xx = 0.0, yy = 0.0;
};

struct AutoAlignResult
{
    bool valid = false;
    float delayMs = 0.0f;
    bool invert = false;
    float correlationBefore = 0.0f;   // con retardo 0 y sin invertir
    float correlationAfter = 0.0f;    // con el ajuste propuesto
};

/** Busca el retardo (0 a maxDelayMs) y la polaridad del bajo que más lo suman al kick por debajo de 200 Hz.
    Se ejecuta fuera del hilo de audio. A igualdad práctica de resultado (2 %), se queda con el retardo más corto:
    desplazar un ciclo entero también «alinea» una nota sostenida, pero no es lo que se busca. */
inline AutoAlignResult analyseAlignment (const std::vector<float>& kick, const std::vector<float>& bass, double sampleRate, double maxDelayMs = 20.0)
{
    AutoAlignResult result;
    const int n = (int) std::min (kick.size(), bass.size());
    const int maxDelay = (int) (maxDelayMs * 0.001 * sampleRate);
    if (n < maxDelay * 3)
        return result;

    std::vector<double> k ((size_t) n), b ((size_t) n);
    Biquad kickFilter, bassFilter;
    kickFilter.setLowPass2 (sampleRate, 200.0);
    bassFilter.setLowPass2 (sampleRate, 200.0);
    double kickEnergy = 0.0, bassEnergy = 0.0;
    for (int i = 0; i < n; ++i)
    {
        k[(size_t) i] = kickFilter.process (kick[(size_t) i]);
        b[(size_t) i] = bassFilter.process (bass[(size_t) i]);
        if (i >= maxDelay)
        {
            kickEnergy += k[(size_t) i] * k[(size_t) i];
            bassEnergy += b[(size_t) i] * b[(size_t) i];
        }
    }
    const double norm = std::sqrt (kickEnergy * bassEnergy);
    if (norm < 1.0e-10)
        return result;

    std::vector<double> correlation ((size_t) maxDelay + 1);
    double best = 0.0;
    for (int d = 0; d <= maxDelay; ++d)
    {
        double sum = 0.0;
        for (int i = maxDelay; i < n; ++i)
            sum += k[(size_t) i] * b[(size_t) (i - d)];
        correlation[(size_t) d] = sum / norm;
        best = std::max (best, std::abs (correlation[(size_t) d]));
    }

    // El primer máximo local que llega al 98 % del mejor: exacto en su pico, y el más corto si hay varios equivalentes.
    for (int d = 0; d <= maxDelay; ++d)
    {
        const double here = std::abs (correlation[(size_t) d]);
        const double before = d > 0 ? std::abs (correlation[(size_t) d - 1]) : 0.0;
        const double after = d < maxDelay ? std::abs (correlation[(size_t) d + 1]) : 0.0;
        if (here >= best * 0.98 && here >= before && here >= after)
        {
            result.valid = true;
            result.delayMs = (float) (1000.0 * d / sampleRate);
            result.invert = correlation[(size_t) d] < 0.0;
            result.correlationBefore = (float) correlation[0];
            result.correlationAfter = (float) here;
            break;
        }
    }
    return result;
}

/** Graba un tramo de kick y bajo para el análisis automático. El audio escribe; la interfaz lee cuando está listo. */
class AlignCapture
{
public:
    void prepare (double sampleRate)
    {
        length = (int) (0.4 * sampleRate);
        kick.assign ((size_t) length, 0.0f);
        bass.assign ((size_t) length, 0.0f);
        state.store (idle);
    }

    /** Interfaz: pide una captura. Empieza con el siguiente kick. */
    void request() noexcept { state.store (armed); }
    bool isReady() const noexcept { return state.load() == ready; }
    void release() noexcept { state.store (idle); }
    const std::vector<float>& kickData() const noexcept { return kick; }
    const std::vector<float>& bassData() const noexcept { return bass; }

    /** Audio. */
    void process (float kickSample, float bassSample) noexcept
    {
        const int s = state.load (std::memory_order_relaxed);
        if (s == armed && std::abs (kickSample) > 0.02f)
        {
            position = 0;
            state.store (recording, std::memory_order_relaxed);
        }
        else if (s != recording)
            return;

        kick[(size_t) position] = kickSample;
        bass[(size_t) position] = bassSample;
        if (++position >= length)
            state.store (ready);
    }

private:
    enum { idle = 0, armed, recording, ready };
    std::vector<float> kick, bass;
    std::atomic<int> state { idle };
    int length = 0, position = 0;
};
}
