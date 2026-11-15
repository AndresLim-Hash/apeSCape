// Detector de transitorios para el disparo por audio. Sin dependencias del framework ni reservas de memoria.
//
// Principio: se comparan dos envolventes de la señal de detección. La rápida sube al instante y mantiene cada pico
// unos milisegundos (así no ve como golpes nuevos los semiciclos de un kick grave); la lenta sigue a la rápida con
// retraso y representa «lo que ya estaba sonando». Hay golpe cuando la rápida supera a la lenta por un margen.
#pragma once

#include <algorithm>
#include <cmath>

namespace ape
{
enum class DetectorAlgorithm { classic = 0, complex, dense };

struct DetectorParams
{
    DetectorAlgorithm algorithm = DetectorAlgorithm::classic;
    float sensitivity = 0.5f;       // 0..1: cuánto tiene que destacar un golpe sobre lo anterior
    float thresholdDb = -40.0f;     // por debajo de este nivel nada dispara
    float highPassHz = 30.0f;       // <= 0: apagado
    float lowPassHz = 250.0f;       // >= 20000: apagado
    float minIntervalMs = 30.0f;    // separación mínima entre dos disparos
    float groupMs = 25.0f;          // solo Complex: los ataques dentro de esta ventana cuentan como un golpe
};

struct Detection
{
    bool fired = false;
    int onsetAge = 0;               // muestras transcurridas desde que empezó a subir el golpe
};

/** Filtro de segundo orden (Butterworth) con estado en doble precisión. */
class DetectorFilter
{
public:
    void setLowPass (double sampleRate, double hz) noexcept { set (sampleRate, hz, false); }
    void setHighPass (double sampleRate, double hz) noexcept { set (sampleRate, hz, true); }
    void reset() noexcept { z1 = z2 = 0.0; }

    double process (double x) noexcept
    {
        const double y = b0 * x + z1;
        z1 = b1 * x - a1 * y + z2;
        z2 = b2 * x - a2 * y;
        return y;
    }

private:
    void set (double sampleRate, double hz, bool highPass) noexcept
    {
        const double w = 2.0 * 3.14159265358979323846 * std::clamp (hz, 5.0, sampleRate * 0.45) / sampleRate;
        const double cosw = std::cos (w), alpha = std::sin (w) / std::sqrt (2.0);
        const double a0 = 1.0 + alpha;
        b1 = (highPass ? -(1.0 + cosw) : (1.0 - cosw)) / a0;
        b0 = b2 = std::abs (b1) * 0.5;
        a1 = -2.0 * cosw / a0;
        a2 = (1.0 - alpha) / a0;
    }

    double b0 = 1.0, b1 = 0.0, b2 = 0.0, a1 = 0.0, a2 = 0.0, z1 = 0.0, z2 = 0.0;
};

/** Un detector de una banda: las dos envolventes y la decisión con histéresis. */
class OnsetCore
{
public:
    void prepare (double newSampleRate) noexcept
    {
        sampleRate = newSampleRate;
        fast = slow = 0.0f;
        holdCounter = 0;
        riseAge = 0;
        sincePeak = 1 << 20;
        gapSamples = (int) (0.0015 * sampleRate);
        maxAgeSamples = (int) (0.004 * sampleRate);
        armed = true;
    }

    void configure (double holdMs, double releaseMs, double slowMs) noexcept
    {
        holdSamples = (int) (holdMs * 0.001 * sampleRate);
        releaseCoef = (float) std::exp (-1.0 / (releaseMs * 0.001 * sampleRate));
        slowCoef = (float) (1.0 - std::exp (-1.0 / (slowMs * 0.001 * sampleRate)));
    }

    /** ratioOn: cuántas veces tiene que superar la envolvente rápida a la lenta. threshold: nivel mínimo, lineal. */
    Detection process (float x, float ratioOn, float threshold) noexcept
    {
        const float level = std::abs (x);
        // Edad de la subida en curso: un ataque es una racha de picos nuevos seguidos. Un pico separado del anterior
        // por más de 1,5 ms empieza otra racha; así un rebote de la cola anterior no adelanta el inicio estimado.
        ++riseAge;
        ++sincePeak;
        if (level > fast)
        {
            if (sincePeak > gapSamples)
                riseAge = 0;
            sincePeak = 0;
        }

        if (level >= fast)
        {
            fast = level;
            holdCounter = holdSamples;
        }
        else if (holdCounter > 0)
            --holdCounter;
        else
            fast *= releaseCoef;

        const float reference = slow + noiseFloor;

        Detection result;
        if (armed && fast > reference * ratioOn && fast > threshold)
        {
            armed = false;
            result.fired = true;
            result.onsetAge = std::min (riseAge, maxAgeSamples);
        }
        else if (! armed && fast < reference * (1.0f + (ratioOn - 1.0f) * 0.4f))
            armed = true;                                          // histéresis: se rearma cuando la lenta alcanza a la rápida

        // La referencia sube despacio pero baja con la señal: tras la cola de un golpe, el siguiente se mide contra
        // lo que queda sonando, no contra el pico anterior.
        slow = fast < slow ? fast : slow + slowCoef * (fast - slow);
        return result;
    }

    float level() const noexcept { return fast; }

private:
    static constexpr float noiseFloor = 1.0e-4f;   // -80 dBFS: el silencio no cuenta como referencia
    double sampleRate = 48000.0;
    float fast = 0.0f, slow = 0.0f, releaseCoef = 0.0f, slowCoef = 0.0f;
    int holdSamples = 0, holdCounter = 0, riseAge = 0, sincePeak = 0, gapSamples = 0, maxAgeSamples = 0;
    bool armed = true;
};

class TransientDetector
{
public:
    void prepare (double newSampleRate) noexcept
    {
        sampleRate = newSampleRate;
        main.prepare (sampleRate);
        low.prepare (sampleRate);
        highPass.reset();
        lowPass.reset();
        lowBand.reset();
        lowBand.setLowPass (sampleRate, 180.0);
        sinceLast = 1 << 30;
        configured = false;
    }

    /** Una vez por bloque: recalcula filtros y constantes solo si algo ha cambiado. */
    void setParams (const DetectorParams& p) noexcept
    {
        if (configured && p.algorithm == params.algorithm && p.sensitivity == params.sensitivity && p.thresholdDb == params.thresholdDb
            && p.highPassHz == params.highPassHz && p.lowPassHz == params.lowPassHz && p.minIntervalMs == params.minIntervalMs && p.groupMs == params.groupMs)
            return;

        params = p;
        configured = true;
        useHighPass = p.highPassHz > 0.0f;
        useLowPass = p.lowPassHz < 20000.0f;
        if (useHighPass) highPass.setHighPass (sampleRate, p.highPassHz);
        if (useLowPass) lowPass.setLowPass (sampleRate, p.lowPassHz);

        // Mantenimiento del pico, caída de la envolvente rápida y retraso de la lenta, en ms.
        switch (p.algorithm)
        {
            case DetectorAlgorithm::classic: main.configure (12.0, 15.0, 40.0); break;
            case DetectorAlgorithm::complex: main.configure (20.0, 20.0, 60.0); break;
            case DetectorAlgorithm::dense:   main.configure (7.0, 6.0, 14.0);   break;
        }
        low.configure (20.0, 20.0, 60.0);

        const float marginDb = 12.0f - 10.5f * std::clamp (p.sensitivity, 0.0f, 1.0f);    // de 12 dB (0 %) a 1,5 dB (100 %)
        ratioOn = std::pow (10.0f, marginDb / 20.0f);
        threshold = std::pow (10.0f, p.thresholdDb / 20.0f);
        const float guardMs = p.algorithm == DetectorAlgorithm::complex ? std::max (p.minIntervalMs, p.groupMs) : p.minIntervalMs;
        minIntervalSamples = (int) (guardMs * 0.001f * (float) sampleRate);
    }

    Detection process (float input) noexcept
    {
        double x = (double) input;
        if (useHighPass) x = highPass.process (x);
        const double band = useLowPass ? lowPass.process (x) : x;

        Detection result = main.process ((float) band, ratioOn, threshold);
        if (params.algorithm == DetectorAlgorithm::complex)
        {
            // Segunda vía solo con los graves: encuentra el bombo aunque lleve capas encima.
            const Detection second = low.process ((float) lowBand.process (x), ratioOn, threshold);
            if (second.fired && ! result.fired)
                result = second;
        }

        if (sinceLast < (1 << 30))
            ++sinceLast;
        if (result.fired)
        {
            if (sinceLast < minIntervalSamples)
                result.fired = false;
            else
                sinceLast = 0;
        }
        return result;
    }

    /** Nivel actual de la envolvente rápida: mide la fuerza del golpe mientras se espera a dispararlo. */
    float level() const noexcept { return main.level(); }

private:
    double sampleRate = 48000.0;
    DetectorParams params;
    DetectorFilter highPass, lowPass, lowBand;
    OnsetCore main, low;
    float ratioOn = 2.0f, threshold = 0.01f;
    int minIntervalSamples = 0, sinceLast = 1 << 30;
    bool useHighPass = true, useLowPass = true, configured = false;
};
}
