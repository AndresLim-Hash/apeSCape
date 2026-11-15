// Pruebas del núcleo DSP sin framework: se ejecutan con ctest o directamente.
#include "../src/dsp/Engine.h"
#include "TestSignals.h"

#include <cstdio>
#include <vector>

namespace
{
int failures = 0;

void check (bool ok, const char* what, double value = 0.0)
{
    if (! ok || std::getenv ("APE_VERBOSE") != nullptr)
        std::printf ("[%s] %s (%g)\n", ok ? "PASS" : "FAIL", what, value);
    failures += ok ? 0 : 1;
}

ape::EngineParams stageOne (float mix = 1.0f, ape::TriggerMode mode = ape::TriggerMode::sync)
{
    ape::EngineParams params;
    params.stages[0].on = true;
    params.stages[0].mix = mix;
    params.mode = mode;
    return params;
}

struct Render
{
    std::vector<float> gain;      // salida para una entrada continua de valor 1
    int latency = 0;
};

// Entrada principal continua de valor 1: la salida es la ganancia aplicada. Las notas llevan su posición absoluta en `offset`.
Render render (double rate, int block, double seconds, const ape::EngineParams& params, const std::vector<float>* sidechain = nullptr,
               const std::vector<ape::NoteEvent>& notes = {}, const ape::Shape* custom = nullptr)
{
    ape::Engine engine;
    engine.prepare (rate, block);
    if (custom != nullptr)
        engine.setCustomShape (0, *custom);

    const int frames = (int) (seconds * rate);
    Render result;
    result.gain.assign ((size_t) frames, 1.0f);
    result.latency = engine.latencySamples (params);
    std::vector<ape::NoteEvent> local;

    for (int start = 0; start < frames; start += block)
    {
        const int n = std::min (block, frames - start);
        float* channel[1] = { result.gain.data() + start };
        const float* side[1] = { sidechain != nullptr ? sidechain->data() + start : nullptr };
        local.clear();
        for (const auto& note : notes)
            if (note.offset >= start && note.offset < start + n)
                local.push_back ({ note.offset - start, note.on, note.velocity });

        ape::TransportInfo transport { 120.0, (double) start / rate * 2.0, true, true };
        engine.process (channel, 1, side, sidechain != nullptr ? 1 : 0, n, transport, params, local.data(), (int) local.size());
    }
    return result;
}

float maxDifference (const std::vector<float>& a, const std::vector<float>& b)
{
    float diff = 0.0f;
    for (size_t i = 0; i < a.size(); ++i)
        diff = std::max (diff, std::abs (a[i] - b[i]));
    return diff;
}

int countDucks (const std::vector<float>& gain)
{
    int count = 0;
    for (size_t i = 1; i < gain.size(); ++i)
        count += (gain[i] < 0.5f && gain[i - 1] >= 0.5f) ? 1 : 0;
    return count;
}

void shapeTests()
{
    std::printf ("--- formas\n");
    for (int index = 0; index < ape::factory::count; ++index)
    {
        const auto shape = ape::factory::shape (index);
        float lo = 1.0f, hi = 0.0f;
        for (int i = 0; i <= 2000; ++i)
        {
            const float v = shape.evaluate ((float) i / 2000.0f);
            lo = std::min (lo, v);
            hi = std::max (hi, v);
        }
        check (lo >= 0.0f && hi <= 1.0f && lo < 0.5f, "forma de fábrica entre 0 y 1 y con ducking", (double) index);
    }
    check (std::abs (ape::curveSegment (0.5f, 0.0f) - 0.5f) < 1.0e-6f, "segmento recto con curve = 0");
    check (std::abs (ape::curveSegment (1.0f, 0.7f) - 1.0f) < 1.0e-6f && ape::curveSegment (0.0f, 0.7f) == 0.0f, "segmento curvo: extremos exactos");

    bool monotonic = true;
    for (const float curve : { -1.0f, -0.3f, 0.4f, 1.0f })
    {
        double previous = -1.0;
        for (int i = 0; i <= 1000; ++i)
        {
            const double w = ape::warpPhase (i / 1000.0, curve);
            monotonic = monotonic && w > previous && w >= 0.0 && w <= 1.0 + 1.0e-12;
            previous = w;
        }
        monotonic = monotonic && std::abs (ape::warpPhase (1.0, curve) - 1.0) < 1.0e-12 && ape::warpPhase (0.0, curve) == 0.0;
    }
    check (monotonic, "la curva deforma el tiempo sin mover los extremos y sin retroceder");

    // Forma desordenada y fuera de rango: se ordena y se recorta.
    const ape::Shape messy ({ { 0.7f, 2.0f, 5.0f }, { 0.2f, -1.0f, 0.0f }, { 0.5f, 0.5f, 0.0f } });
    check (messy.getPoints().front().x == 0.0f && messy.getPoints().back().x == 1.0f && messy.evaluate (0.0f) == 0.0f && messy.evaluate (1.0f) == 1.0f,
           "una forma inválida se normaliza");
}

void syncTests (double rate)
{
    const auto reference = render (rate, 256, 2.0, stageOne()).gain;

    float maxStep = 0.0f;
    for (size_t i = 1; i < reference.size(); ++i)
        maxStep = std::max (maxStep, std::abs (reference[i] - reference[i - 1]));
    check (maxStep <= (float) (1000.0 / rate) * 1.001f, "Sync: sin discontinuidades de ganancia", maxStep);

    const int beat = (int) (rate * 0.5);
    check (reference[(size_t) (beat + (int) (0.05 * beat))] < 1.0e-4f, "Sync: ducking completo al 5 % del ciclo");
    check (reference[(size_t) (beat + (int) (0.6 * beat))] > 0.9999f, "Sync: ganancia 1 al 60 % del ciclo");

    for (const int block : { 32, 64, 128, 512, 1024, 37 })
        check (maxDifference (reference, render (rate, block, 2.0, stageOne()).gain) < 1.0e-5f, "Sync: idéntico con otro tamaño de bloque", (double) block);

    bool exact = true;
    for (const float v : render (rate, 256, 1.0, stageOne (0.0f)).gain)
        exact = exact && v == 1.0f;
    check (exact, "mix 0 % deja la señal intacta bit a bit");
    check (render (rate, 256, 0.1, stageOne()).latency == 0, "Sync: latencia 0");

    // Las cuatro etapas en serie multiplican sus ganancias.
    auto four = stageOne (0.5f);
    for (int s = 1; s < ape::numStages; ++s)
        four.stages[(size_t) s] = four.stages[0];
    check (std::abs (render (rate, 256, 2.0, four).gain[(size_t) (beat + (int) (0.05 * beat))] - 0.0625f) < 1.0e-4f, "cuatro etapas al 50 % en serie dan 0,5^4");

    // Forma personalizada entregada por el buzón.
    auto customParams = stageOne();
    customParams.stages[0].shape = ape::customShapeIndex;
    const ape::Shape half ({ { 0.0f, 0.25f, 0.0f }, { 1.0f, 0.25f, 0.0f } });
    check (std::abs (render (rate, 256, 1.0, customParams, nullptr, {}, &half).gain.back() - 0.25f) < 1.0e-5f, "forma personalizada aplicada");
}

void midiTests (double rate)
{
    const int beat = (int) (rate * 0.5);
    const int noteAt = beat + 101;
    const auto params = stageOne (1.0f, ape::TriggerMode::midi);
    const std::vector<ape::NoteEvent> one { { noteAt, true, 1.0f }, { noteAt + beat / 4, false, 0.0f } };
    const auto reference = render (rate, 256, 3.0, params, nullptr, one);

    bool untouched = true;
    for (int i = 0; i < noteAt; ++i)
        untouched = untouched && reference.gain[(size_t) i] == 1.0f;
    check (untouched, "MIDI: sin nota no hay ducking");
    check (reference.gain[(size_t) noteAt] == 1.0f && reference.gain[(size_t) noteAt + 1] < 1.0f, "MIDI: el ducking empieza en la muestra exacta de la nota");
    check (reference.gain[(size_t) (noteAt + (int) (0.003 * rate))] < 0.01f, "MIDI: ducking completo a los 3 ms");
    check (reference.gain[(size_t) (noteAt + beat)] == 1.0f && reference.gain.back() == 1.0f, "MIDI: un solo ciclo por nota y vuelta al reposo");
    check (reference.latency == 0, "MIDI: latencia 0");
    for (const int block : { 32, 512, 37 })
        check (maxDifference (reference.gain, render (rate, block, 3.0, params, nullptr, one).gain) < 1.0e-5f, "MIDI: idéntico con otro tamaño de bloque", (double) block);

    auto velocity = params;
    velocity.velocityDepth = 1.0f;
    const std::vector<ape::NoteEvent> softNote { { noteAt, true, 0.25f } };
    const auto soft = render (rate, 256, 2.0, velocity, nullptr, softNote).gain;
    check (std::abs (soft[(size_t) (noteAt + (int) (0.01 * rate))] - 0.75f) < 1.0e-3f, "MIDI: velocity 25 % con profundidad por velocity = ducking del 25 %");

    auto hold = params;
    hold.midiHold = true;
    const std::vector<ape::NoteEvent> longNote { { noteAt, true, 1.0f }, { noteAt + 3 * beat, false, 0.0f } };
    const auto held = render (rate, 256, 4.0, hold, nullptr, longNote).gain;
    check (held[(size_t) (noteAt + 2 * beat)] < 0.01f, "MIDI Mantener: la nota pulsada retiene el ducking");
    check (held[(size_t) (noteAt + 4 * beat)] == 1.0f, "MIDI Mantener: al soltar, el ciclo termina");

    // Dos notas seguidas: la segunda reinicia el ciclo.
    const std::vector<ape::NoteEvent> two { { noteAt, true, 1.0f }, { noteAt + beat / 4, true, 1.0f } };
    check (countDucks (render (rate, 256, 3.0, params, nullptr, two).gain) == 2, "MIDI: una nota durante un ciclo lo reinicia");
}

void detectorTests (double rate)
{
    struct Case { const char* pattern; int tolerance[3]; };   // disparos de más o de menos admitidos por algoritmo
    const Case cases[] = { { "kick", { 0, 0, 0 } }, { "kick2", { 0, 0, 0 } }, { "roll", { 0, 0, 0 } }, { "kickhat", { 0, 0, 0 } }, { "soft", { 0, 0, 0 } } };
    const char* names[] = { "Clásico", "Complejo", "Denso" };

    for (int algorithm = 0; algorithm < 3; ++algorithm)
        for (const auto& c : cases)
        {
            const auto pattern = testsignals::make (c.pattern, rate, 8.0);
            ape::TransientDetector detector;
            detector.prepare (rate);
            ape::DetectorParams params;
            params.algorithm = (ape::DetectorAlgorithm) algorithm;
            detector.setParams (params);

            int fired = 0, matched = 0;
            double worstDelayMs = 0.0, worstOnsetErrorMs = 0.0;
            for (int i = 0; i < (int) pattern.audio.size(); ++i)
            {
                const auto d = detector.process (pattern.audio[(size_t) i]);
                if (! d.fired)
                    continue;
                ++fired;
                for (const int onset : pattern.onsets)
                    if (i >= onset && i - onset < (int) (0.02 * rate))
                    {
                        ++matched;
                        worstDelayMs = std::max (worstDelayMs, 1000.0 * (i - onset) / rate);
                        worstOnsetErrorMs = std::max (worstOnsetErrorMs, 1000.0 * std::abs ((i - d.onsetAge) - onset) / rate);
                        break;
                    }
            }
            const int expected = (int) pattern.onsets.size();
            char label[160];
            std::snprintf (label, sizeof label, "%s / %s: %d disparos de %d (acertados %d), retraso máx %.2f ms, error de inicio máx %.2f ms",
                           names[algorithm], c.pattern, fired, expected, matched, worstDelayMs, worstOnsetErrorMs);
            std::printf ("      %s\n", label);
            check (std::abs (fired - expected) <= c.tolerance[algorithm] && matched >= expected - c.tolerance[algorithm], label);
            // Un golpe aislado se decide en ~1 ms; uno que cae sobre la cola del anterior tarda más porque ambos se cancelan al principio.
            const bool overlapping = std::string (c.pattern) == "kick2";
            check (worstDelayMs <= (overlapping ? 5.0 : 1.5), "detector: tiempo hasta decidir", worstDelayMs);
            // Limitación conocida: en ese caso el inicio se estima hasta 4,2 ms tarde (se toma el segundo semiciclo como inicio).
            check (worstOnsetErrorMs <= (overlapping ? 4.5 : 1.0), "detector: error al estimar el inicio del golpe", worstOnsetErrorMs);
        }
}

void audioModeTests (double rate)
{
    const auto pattern = testsignals::make ("kick", rate, 4.0);
    auto params = stageOne (1.0f, ape::TriggerMode::audio);
    const auto result = render (rate, 256, 4.0, params, &pattern.audio);
    const int expectedLatency = (int) std::lround (0.005 * rate);
    check (result.latency == expectedLatency, "Audio: latencia declarada = anticipación (5 ms)", result.latency);
    // El primer kick cae dentro del arranque de la línea de retardo (salida aún en 0): se cuentan los demás.
    check (countDucks (result.gain) == (int) pattern.onsets.size() - 1, "Audio: un ducking por kick", countDucks (result.gain));
    if (std::getenv ("APE_VERBOSE") != nullptr)
        for (int i = pattern.onsets[1]; i < pattern.onsets[1] + (int) (0.012 * rate); i += (int) (rate / 4000))
            std::printf ("      +%.2f ms: %.3f\n", 1000.0 * (i - pattern.onsets[1]) / rate, result.gain[(size_t) i]);

    // En la salida, el kick (que el DAW retrasa lo mismo que nosotros) llega en onset + latencia: para entonces el bajo ya está abajo.
    bool before = true;
    double worstLeadMs = 1.0e9;
    for (size_t k = 1; k + 1 < pattern.onsets.size(); ++k)
    {
        const int arrival = pattern.onsets[k] + result.latency;
        before = before && result.gain[(size_t) arrival] < 0.5f;
        int first = arrival;
        while (first > 0 && result.gain[(size_t) first] < 0.5f)
            --first;
        worstLeadMs = std::min (worstLeadMs, 1000.0 * (arrival - first) / rate);
    }
    check (before && worstLeadMs >= 1.4, "Audio: el ducking cruza 0,5 al menos 1,4 ms antes de que llegue el kick", worstLeadMs);
    std::printf ("      el ducking cruza 0,5 como mínimo %.2f ms antes del kick\n", worstLeadMs);

    for (const int block : { 32, 512, 37 })
        check (maxDifference (result.gain, render (rate, block, 4.0, params, &pattern.audio).gain) < 1.0e-5f, "Audio: idéntico con otro tamaño de bloque", (double) block);

    // Retardo real = latencia declarada.
    ape::Engine engine;
    engine.prepare (rate, 256);
    auto quiet = stageOne (0.0f, ape::TriggerMode::audio);
    quiet.lookaheadMs = 8.0f;
    std::vector<float> impulse ((size_t) rate, 0.0f);
    impulse[100] = 1.0f;
    float* channel[1] = { impulse.data() };
    engine.process (channel, 1, nullptr, 0, (int) impulse.size(), {}, quiet);
    int peak = 0;
    for (int i = 0; i < (int) impulse.size(); ++i)
        if (impulse[(size_t) i] > 0.5f)
            peak = i;
    check (peak - 100 == engine.latencySamples (quiet), "Audio: retardo medido = latencia declarada (8 ms)", peak - 100);

    // Profundidad según la fuerza del golpe.
    const auto softPattern = testsignals::make ("soft", rate, 4.0);
    params.dynamicDepth = 1.0f;
    const auto dynamic = render (rate, 256, 4.0, params, &softPattern.audio).gain;
    const int beat = (int) (rate * 0.5);
    float deepest[4];
    for (int b = 4; b < 8; ++b)
    {
        deepest[b - 4] = 1.0f;
        for (int i = b * beat; i < (b + 1) * beat && i < (int) dynamic.size(); ++i)
            deepest[b - 4] = std::min (deepest[b - 4], dynamic[(size_t) i]);
    }
    check (deepest[0] < 0.05f && deepest[1] > deepest[0] + 0.2f && deepest[2] > deepest[1] && deepest[3] > deepest[2],
           "Audio: con profundidad según golpe, los golpes flojos atenúan menos", deepest[3]);
}
}

int main()
{
    shapeTests();
    for (const double rate : { 44100.0, 48000.0, 88200.0, 96000.0 })
    {
        std::printf ("--- %.0f Hz\n", rate);
        syncTests (rate);
        midiTests (rate);
        detectorTests (rate);
        audioModeTests (rate);
    }
    std::printf ("\n%s (%d fallos)\n", failures == 0 ? "TODO CORRECTO" : "HAY FALLOS", failures);
    return failures == 0 ? 0 : 1;
}
