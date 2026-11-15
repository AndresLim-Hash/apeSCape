// Pruebas del núcleo DSP sin framework: se ejecutan con ctest o directamente.
#include "../src/dsp/Engine.h"

#include <cstdio>
#include <vector>

namespace
{
int failures = 0;

void check (bool ok, const char* what, double value = 0.0)
{
    std::printf ("[%s] %s (%g)\n", ok ? "PASS" : "FAIL", what, value);
    failures += ok ? 0 : 1;
}

ape::EngineParams stageOne (float mix = 1.0f)
{
    ape::EngineParams params;
    params.stages[0] = { true, mix, 1.0, 0.0 };
    return params;
}

// Procesa una señal continua de valor 1 y devuelve la ganancia aplicada, bloque a bloque.
std::vector<float> render (double rate, int block, double seconds, const ape::EngineParams& params, double bpm = 120.0, bool playing = true)
{
    ape::Engine engine;
    engine.prepare (rate, block);
    const int frames = (int) (seconds * rate);
    std::vector<float> out ((size_t) frames, 1.0f);
    for (int start = 0; start < frames; start += block)
    {
        const int n = std::min (block, frames - start);
        float* channel[1] = { out.data() + start };
        ape::TransportInfo transport { bpm, (double) start / rate * bpm / 60.0, true, playing };
        engine.process (channel, 1, n, transport, params);
    }
    return out;
}
}

int main()
{
    // 1. Forma: extremos fijos, sin sobrepaso, curva recta cuando curve = 0.
    {
        const auto shape = ape::factory::clasica();
        float lo = 1.0f, hi = 0.0f;
        for (int i = 0; i <= 1000; ++i)
        {
            const float v = shape.evaluate ((float) i / 1000.0f);
            lo = std::min (lo, v);
            hi = std::max (hi, v);
        }
        check (lo >= 0.0f && hi <= 1.0f, "la forma se mantiene entre 0 y 1", hi);
        check (std::abs (ape::curveSegment (0.5f, 0.0f) - 0.5f) < 1.0e-6f, "segmento recto con curve = 0");
        check (std::abs (ape::curveSegment (1.0f, 0.7f) - 1.0f) < 1.0e-6f && ape::curveSegment (0.0f, 0.7f) == 0.0f, "segmento curvo: extremos exactos");
    }

    for (const double rate : { 44100.0, 48000.0, 88200.0, 96000.0 })
    {
        std::printf ("--- %.0f Hz\n", rate);
        const auto reference = render (rate, 256, 2.0, stageOne());

        // 2. Continuidad: ningún salto mayor que el límite de 1 ms a escala completa.
        float maxStep = 0.0f;
        for (size_t i = 1; i < reference.size(); ++i)
            maxStep = std::max (maxStep, std::abs (reference[i] - reference[i - 1]));
        check (maxStep <= (float) (1000.0 / rate) * 1.001f, "sin discontinuidades de ganancia", maxStep);

        // 3. Precisión temporal: el ducking llega a fondo y vuelve a 1 en cada negra, a la muestra.
        const int beat = (int) (rate * 0.5);
        const float atBottom = reference[(size_t) (beat + (int) (0.05 * beat))];
        const float recovered = reference[(size_t) (beat + (int) (0.6 * beat))];
        check (atBottom < 1.0e-4f, "ducking completo al 5 % del ciclo", atBottom);
        check (recovered > 0.9999f, "ganancia 1 al 60 % del ciclo", recovered);

        // 4. El resultado no depende del tamaño de bloque del DAW.
        for (const int block : { 32, 64, 128, 512, 1024, 37 })
        {
            const auto other = render (rate, block, 2.0, stageOne());
            float diff = 0.0f;
            for (size_t i = 0; i < reference.size(); ++i)
                diff = std::max (diff, std::abs (reference[i] - other[i]));
            check (diff < 1.0e-5f, "idéntico con otro tamaño de bloque", (double) block);
        }

        // 5. Mix 0 y etapa apagada: señal intacta, bit a bit.
        auto off = stageOne (0.0f);
        const auto untouched = render (rate, 256, 1.0, off);
        bool exact = true;
        for (const float v : untouched)
            exact = exact && v == 1.0f;
        check (exact, "mix 0 % deja la señal intacta");

        // 6. Latencia: 0 por defecto; con anticipación, el retardo real coincide con el declarado.
        ape::Engine engine;
        engine.prepare (rate, 256);
        auto params = stageOne (0.0f);
        check (engine.latencySamples (params) == 0, "latencia 0 en modo Sync");
        params.lookahead = true;
        const int declared = engine.latencySamples (params);
        std::vector<float> impulse ((size_t) rate, 0.0f);
        impulse[100] = 1.0f;
        float* channel[1] = { impulse.data() };
        engine.process (channel, 1, (int) impulse.size(), {}, params);
        int peak = 0;
        for (int i = 0; i < (int) impulse.size(); ++i)
            if (impulse[(size_t) i] > 0.5f)
                peak = i;
        check (peak - 100 == declared, "retardo medido = latencia declarada", (double) declared);
    }

    std::printf ("\n%s (%d fallos)\n", failures == 0 ? "TODO CORRECTO" : "HAY FALLOS", failures);
    return failures == 0 ? 0 : 1;
}
