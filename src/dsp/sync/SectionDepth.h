// Cantidad de sidechain por sección: qué parte (0..1) del ducking se aplica en cada punto de la canción, muestra a muestra.
// Sin dependencias del framework y sin reservas de memoria.
#pragma once

#include <algorithm>
#include <array>
#include <cmath>

namespace ape
{
/** Lo que el audio necesita saber de las secciones. La rellena el hilo de mensajes; el audio usa su propia copia. */
struct SectionTable
{
    static constexpr int maxMarks = 256;
    bool on = false;                          // apagada: siempre la cantidad normal (1)
    int count = 0;                            // localizadores del Arrangement, ordenados por tiempo
    std::array<double, maxMarks> beats {};
    std::array<float, maxMarks> amounts {};
    bool scene = false;                       // suena una escena de Session: manda sobre los localizadores
    float sceneAmount = 1.0f;
    bool next = false;                        // escena lanzada, y el pulso en que entra
    double nextBeat = 0.0;
    float nextAmount = 1.0f;

    bool operator== (const SectionTable& o) const noexcept
    {
        return on == o.on && count == o.count && scene == o.scene && sceneAmount == o.sceneAmount && next == o.next && nextBeat == o.nextBeat
            && nextAmount == o.nextAmount && std::equal (beats.begin(), beats.begin() + count, o.beats.begin())
            && std::equal (amounts.begin(), amounts.begin() + count, o.amounts.begin());
    }
};

struct SectionInput
{
    const SectionTable* table = nullptr;
    double loopStart = 0.0, loopEnd = 0.0;    // bucle del DAW, en negras; loopEnd <= loopStart: sin bucle
};

/** Cambia de una cantidad a otra en `glideMs` como mucho y termina `leadMs` antes de la sección: el primer kick, cuyo ducking
    puede empezar ese poco antes, ya suena con la cantidad nueva. */
class SectionDepth
{
public:
    static constexpr double glideMs = 20.0, leadMs = 3.0;

    void prepare (double sampleRate) noexcept
    {
        step = (float) (1000.0 / (glideMs * sampleRate));
        aheadSamples = (glideMs + leadMs) * 0.001 * sampleRate;
        current = 1.0f;
        primed = false;
        previous = -1.0e9;
    }

    /** Una vez por bloque: la tabla puede haber cambiado. */
    void beginBlock (const SectionInput& newInput) noexcept
    {
        input = newInput;
        from = 1.0;
        to = 0.0;           // sin tramo recordado
    }

    /** `beat`: la posición de lo que sale ahora. `moving`: la canción avanza. */
    float process (double beat, double beatsPerSample, bool moving) noexcept
    {
        float target = 1.0f;
        if (input.table != nullptr && input.table->on)
        {
            const double length = input.loopEnd - input.loopStart;
            if (moving && length > 0.0)
            {
                // Tras saltar al principio del bucle, con latencia, aún está saliendo el final.
                if (beat < input.loopStart && std::abs (beat + length - previous) < 0.05)
                    beat += length;
            }
            previous = beat;
            double look = beat;
            if (moving)
            {
                look += aheadSamples * beatsPerSample;
                if (length > 0.0 && beat < input.loopEnd && look >= input.loopEnd)
                    look = input.loopStart + std::fmod (look - input.loopEnd, length);
            }
            target = amountAt (look, moving);
        }
        if (! primed)
        {
            primed = true;
            current = target;
        }
        current += std::clamp (target - current, -step, step);
        return current;
    }

private:
    float amountAt (double beat, bool moving) noexcept
    {
        const auto& t = *input.table;
        if (moving && t.next && beat >= t.nextBeat)
            return t.nextAmount;
        if (t.scene)
            return t.sceneAmount;
        if (beat >= from && beat < to)
            return held;
        const auto begin = t.beats.begin(), end = begin + t.count;
        const auto after = std::upper_bound (begin, end, beat + 1.0e-9);
        const auto index = (int) (after - begin);
        from = index > 0 ? t.beats[(size_t) index - 1] : -1.0e12;
        to = index < t.count ? t.beats[(size_t) index] - 1.0e-9 : 1.0e12;
        held = index > 0 ? t.amounts[(size_t) index - 1] : 1.0f;      // antes del primer localizador, la normal
        return held;
    }

    SectionInput input;
    float step = 1.0f, current = 1.0f, held = 1.0f;
    double aheadSamples = 0.0, previous = -1.0e9, from = 1.0, to = 0.0;
    bool primed = false;
};
}
