// Alineación entre kick y bajo, la parte que corre en el hilo de audio:
//  - GlidingDelay: el Delay del bajo, con fracciones de muestra y cambios deslizados (sin clics ni huecos).
//  - CorrelationMeter: la luz de coherencia, medida solo mientras suena el kick.
//  - AlignCapture: graba varios golpes (kick y bajo) para el análisis de Auto, que está en PhaseAnalysis.h.
// Nada de esto reserva memoria ni hace cálculos caros mientras procesa.
#pragma once

#include "../core/Biquad.h"

#include <array>
#include <atomic>
#include <vector>

namespace ape
{
/** Retardo del bajo, de 0 a maxMs, con fracciones de muestra (interpolación de Lagrange de 6 puntos; con un
    número entero de muestras la salida es exactamente la entrada retrasada). Al cambiar el valor, el punto de
    lectura se desliza con velocidad limitada (como mucho un 4 %: unos 0,7 semitonos durante el deslizamiento)
    y suavizada, en vez de fundir dos lecturas: un fundido entre dos retardos en contrafase vacía el bajo a
    mitad de camino. El primer valor tras preparar se aplica sin deslizar (al cargar un proyecto). */
class GlidingDelay
{
public:
    static constexpr int taps = 6;
    static constexpr double maxSpeed = 0.04;        // muestras de retardo por muestra

    void prepare (double sampleRate, double maxMs)
    {
        length = (int) std::ceil (maxMs * 0.001 * sampleRate) + taps + 2;
        buffer.assign ((size_t) length, 0.0f);
        writeIndex = 0;
        smoothCoef = 1.0 - std::exp (-1.0 / (0.004 * sampleRate));
        follower = current = 0.0;
        snap = true;
    }

    double currentDelay() const noexcept { return current; }
    bool isSettled (double target) const noexcept { return current == target; }

    float process (float input, double delaySamples) noexcept
    {
        delaySamples = std::clamp (delaySamples, 0.0, (double) (length - taps - 1));
        if (snap)
        {
            follower = current = delaySamples;
            snap = false;
        }
        else if (current != delaySamples || follower != delaySamples)
        {
            follower += std::clamp (delaySamples - follower, -maxSpeed, maxSpeed);
            current += smoothCoef * (follower - current);
            if (follower == delaySamples && std::abs (current - delaySamples) < 1.0e-7)
                current = delaySamples;
        }

        buffer[(size_t) writeIndex] = input;
        const float out = read (current);
        if (++writeIndex == length)
            writeIndex = 0;
        return out;
    }

private:
    float at (int delay) const noexcept
    {
        const int i = writeIndex - delay;
        return buffer[(size_t) (i < 0 ? i + length : i)];
    }

    float read (double delay) const noexcept
    {
        const int whole = (int) std::floor (delay);
        const double fraction = delay - whole;
        if (fraction == 0.0)
            return at (whole);
        // Seis nodos alrededor del punto (desplazados hacia atrás cerca de 0, donde no hay muestras futuras).
        const int first = std::clamp (whole - 2, 0, length - taps - 1);
        const double u = delay - first;
        double sum = 0.0;
        for (int j = 0; j < taps; ++j)
        {
            double weight = 1.0;
            for (int m = 0; m < taps; ++m)
                if (m != j)
                    weight *= (u - m) / (double) (j - m);
            sum += weight * at (first + j);
        }
        return (float) sum;
    }

    std::vector<float> buffer { 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f };
    int length = 9, writeIndex = 0;
    double follower = 0.0, current = 0.0, smoothCoef = 1.0;
    bool snap = true;
};

/** Coherencia entre el kick y el bajo por debajo de 200 Hz: +1 se suman, -1 se cancelan, 0 no hay relación.
    Solo se mide mientras suena el kick (cuando su envolvente pasa del 10 % de su pico reciente): entre golpes,
    lo que hace el bajo solo no dice nada de cómo suma con el kick. Sin kick, la lectura se queda donde estaba. */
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
        envDecay = std::exp (-1.0 / (0.02 * sampleRate));
        peakDecay = std::exp (-1.0 / (2.0 * sampleRate));
        xy = xx = yy = envelope = peak = 0.0;
    }

    void process (float kick, float bass) noexcept
    {
        const double k = kickFilter.process (kick), b = bassFilter.process (bass);
        envelope = std::max (std::abs (k), envelope * envDecay);
        peak = std::max (envelope, peak * peakDecay);
        if (envelope < 1.0e-4 || envelope < 0.1 * peak)
            return;
        xy += coef * (k * b - xy);
        xx += coef * (k * k - xx);
        yy += coef * (b * b - yy);
    }

    float value() const noexcept
    {
        const double energy = xx * yy;
        return energy > 1.0e-14 ? (float) std::clamp (xy / std::sqrt (energy), -1.0, 1.0) : 0.0f;
    }

private:
    Biquad kickFilter, bassFilter;
    double coef = 0.0, envDecay = 0.0, peakDecay = 0.0, xy = 0.0, xx = 0.0, yy = 0.0, envelope = 0.0, peak = 0.0;
};

/** Graba golpes de kick con el bajo que suena con ellos, para el análisis de Auto. Empieza en un ataque real
    del kick (no en la cola de uno que ya sonaba), guarda 80 ms antes y 280 ms después de cada uno y recoge
    hasta `maxHits` golpes. La interfaz pide la grabación y la lee cuando está lista; el audio solo escribe.
    Termina sola: con todos los golpes, 5 s después del primero, o sin ninguno tras `giveUpSeconds` de audio. */
class AlignCapture
{
public:
    static constexpr int maxHits = 8;                // unos dos compases a 120 BPM: un bajo con varias notas no engaña tanto
    static constexpr double preMs = 80.0, postMs = 280.0;     // 250 ms de ventana + 20 ms de margen de desfase
    static constexpr float minKick = 0.003f;         // -50 dBFS: por debajo, no es un kick que se pueda medir

    void prepare (double newSampleRate)
    {
        sampleRate = newSampleRate;
        pre = (int) std::lround (preMs * 0.001 * sampleRate);
        post = (int) std::lround (postMs * 0.001 * sampleRate);
        for (int h = 0; h < maxHits; ++h)
        {
            kick[(size_t) h].assign ((size_t) (pre + post), 0.0f);
            bass[(size_t) h].assign ((size_t) (pre + post), 0.0f);
        }
        ringKick.assign ((size_t) pre, 0.0f);
        ringBass.assign ((size_t) pre, 0.0f);
        fastRelease = (float) std::exp (-1.0 / (0.010 * sampleRate));
        slowCoef = (float) (1.0 - std::exp (-1.0 / (0.060 * sampleRate)));
        holdoff = (int) (0.1 * sampleRate);
        state.store (idle);
    }

    /** Interfaz: pide una grabación de hasta `count` golpes, después de dejar pasar `settleSeconds` de audio. */
    void request (int count = maxHits, double settleSeconds = 0.0, double giveUpSeconds = 4.0) noexcept
    {
        wantedHits = std::clamp (count, 1, maxHits);
        settleLeft = (long) (settleSeconds * sampleRate);
        giveUp = (long) (giveUpSeconds * sampleRate);
        state.store (requested, std::memory_order_release);
    }
    bool isReady() const noexcept { return state.load (std::memory_order_acquire) == ready; }
    bool isBusy() const noexcept { const int s = state.load (std::memory_order_acquire); return s == requested || s == listening; }
    void release() noexcept { state.store (idle, std::memory_order_release); }

    // Lectura (solo con isReady()). El ataque de cada golpe está en la muestra onsetIndex().
    int hitCount() const noexcept { return hits.load (std::memory_order_acquire); }       // también mientras graba (progreso)
    int onsetIndex() const noexcept { return pre - 1; }
    int hitLength() const noexcept { return pre + post; }
    double rate() const noexcept { return sampleRate; }
    const std::vector<float>& kickHit (int h) const noexcept { return kick[(size_t) h]; }
    const std::vector<float>& bassHit (int h) const noexcept { return bass[(size_t) h]; }

    /** Audio. */
    void process (float kickSample, float bassSample) noexcept
    {
        int s = state.load (std::memory_order_relaxed);
        if (s == idle || s == ready)
            return;
        if (s == requested)
        {
            hits.store (0, std::memory_order_relaxed);
            recording = -1;
            ringFill = ringPos = 0;
            fastEnv = slowEnv = 0.0f;
            sinceOnset = holdoff;
            sinceFirst = listened = 0;
            state.store (listening, std::memory_order_relaxed);
        }
        if (settleLeft > 0)
        {
            --settleLeft;
            return;
        }

        const float level = std::abs (kickSample);
        const float previousSlow = slowEnv;
        fastEnv = std::max (level, fastEnv * fastRelease);
        slowEnv += slowCoef * (fastEnv - slowEnv);
        ringKick[(size_t) ringPos] = kickSample;
        ringBass[(size_t) ringPos] = bassSample;
        if (++ringPos == pre)
            ringPos = 0;
        ringFill = std::min (pre, ringFill + 1);
        ++listened;

        if (recording >= 0)
        {
            const int h = hits.load (std::memory_order_relaxed);
            kick[(size_t) h][(size_t) (pre + recording)] = kickSample;
            bass[(size_t) h][(size_t) (pre + recording)] = bassSample;
            if (++recording == post)
            {
                recording = -1;
                hits.store (h + 1, std::memory_order_release);
                if (h + 1 == wantedHits)
                {
                    state.store (ready, std::memory_order_release);
                    return;
                }
            }
        }
        else if (ringFill == pre && sinceOnset >= holdoff && level >= minKick && fastEnv > 3.0f * previousSlow + 0.002f)
        {
            // Un ataque: lo que hay en el anillo (los últimos `pre` valores, el último es este) va delante.
            for (int i = 0; i < pre; ++i)
            {
                const int from = (ringPos + i) % pre;
                kick[(size_t) hits.load (std::memory_order_relaxed)][(size_t) i] = ringKick[(size_t) from];
                bass[(size_t) hits.load (std::memory_order_relaxed)][(size_t) i] = ringBass[(size_t) from];
            }
            recording = 0;
            sinceOnset = 0;
        }
        ++sinceOnset;

        const int done = hits.load (std::memory_order_relaxed);
        if (done > 0)
            ++sinceFirst;
        if (recording < 0 && ((done > 0 && sinceFirst > (long) (5.0 * sampleRate)) || (done == 0 && listened > giveUp)))
            state.store (ready, std::memory_order_release);
    }

private:
    enum { idle = 0, requested, listening, ready };
    std::array<std::vector<float>, maxHits> kick, bass;
    std::vector<float> ringKick, ringBass;
    std::atomic<int> state { idle };
    double sampleRate = 48000.0;
    std::atomic<int> hits { 0 };
    int pre = 1, post = 1, recording = -1, ringFill = 0, ringPos = 0, holdoff = 1, wantedHits = maxHits;
    long settleLeft = 0, giveUp = 0, sinceOnset = 0, sinceFirst = 0, listened = 0;
    float fastEnv = 0.0f, slowEnv = 0.0f, fastRelease = 0.0f, slowCoef = 0.0f;
};
}
