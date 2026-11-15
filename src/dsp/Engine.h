// Motor de apeSCape: la única puerta entre el plugin (framework) y el DSP. No depende de JUCE.
// FASE 6: cuatro etapas en serie con formas de fábrica y personalizadas, y disparo Sync, MIDI o Audio.
#pragma once

#include "core/DelayLine.h"
#include "core/StageEngine.h"
#include "detector/TransientDetector.h"
#include "sync/SyncClock.h"

#include <array>

namespace ape
{
constexpr int numStages = 4;
constexpr int maxChannels = 2;
constexpr int customShapeIndex = factory::count;   // valor de StageParams::shape que elige la forma personalizada

enum class TriggerMode { sync = 0, midi, audio };

struct StageParams
{
    bool on = false;
    float mix = 0.0f;              // 0..1
    double beatsPerCycle = 1.0;    // negras por ciclo
    double position = 0.0;         // Sync: desplazamiento del ciclo. MIDI/Audio: retraso del comienzo (solo valores positivos). En ciclos
    int shape = 0;                 // 0..factory::count-1, o customShapeIndex
    float curve = 0.0f;            // -1..1: deforma el tiempo de la forma
};

struct EngineParams
{
    std::array<StageParams, numStages> stages;
    TriggerMode mode = TriggerMode::sync;

    // MIDI
    float velocityDepth = 0.0f;    // 0..1: cuánto reduce la profundidad una nota floja
    bool midiHold = false;         // la nota mantenida retiene el ducking en su punto más bajo

    // Audio
    DetectorParams detector;
    bool detectFromMain = false;   // escucha la entrada principal en vez del sidechain
    float lookaheadMs = 5.0f;     // anticipación: es la latencia del modo Audio
    float shiftMs = 0.0f;          // adelanta (-) o retrasa (+) cada disparo
    float dynamicDepth = 0.0f;     // 0..1: cuánto reduce la profundidad un golpe flojo
};

/** Nota MIDI dentro del bloque. */
struct NoteEvent
{
    int offset = 0;
    bool on = true;
    float velocity = 1.0f;         // 0..1
};

class Engine
{
public:
    static constexpr double maxLookaheadMs = 8.0;
    static constexpr double leadMs = 3.0;          // el ducking empieza este tiempo antes del golpe, si la anticipación lo permite

    void prepare (double newSampleRate, int /*maxBlockSize*/)
    {
        sampleRate = newSampleRate;
        clock.prepare (sampleRate);
        detector.prepare (sampleRate);
        for (auto& stage : stages)
            stage.prepare (sampleRate);
        for (auto& delay : delays)
            delay.prepare ((int) std::ceil (maxLookaheadMs * 0.001 * sampleRate) + 1);
        for (int i = 0; i < factory::count; ++i)
            factoryTables[(size_t) i].render (factory::shape (i));
        pendingCount = 0;
        recentPeak = 0.0f;
        peakDecay = (float) std::exp (-1.0 / (4.0 * sampleRate));
    }

    /** Hilo de la interfaz: entrega una forma personalizada nueva para una etapa. */
    void setCustomShape (int stage, const Shape& shape) noexcept { mailboxes[(size_t) stage].post (shape); }

    /** Latencia algorítmica que hay que declarar al DAW con estos parámetros. Solo el modo Audio añade. */
    int latencySamples (const EngineParams& params) const noexcept
    {
        if (params.mode != TriggerMode::audio)
            return 0;
        return (int) std::lround (std::clamp ((double) params.lookaheadMs, 0.0, maxLookaheadMs) * 0.001 * sampleRate);
    }

    /** Procesa en el sitio. sidechain puede ser nullptr (numSidechain = 0). notes: ordenadas por offset. */
    void process (float* const* channels, int numChannels, const float* const* sidechain, int numSidechain, int numSamples,
                  const TransportInfo& transport, const EngineParams& params, const NoteEvent* notes = nullptr, int numNotes = 0) noexcept
    {
        clock.beginBlock (transport);
        numChannels = std::min (numChannels, maxChannels);
        for (int s = 0; s < numStages; ++s)
            mailboxes[(size_t) s].collect (customTables[(size_t) s]);

        const bool audioMode = params.mode == TriggerMode::audio;
        const int lookahead = latencySamples (params);
        if (audioMode)
            detector.setParams (params.detector);
        if (params.mode != lastMode)
        {
            lastMode = params.mode;
            pendingCount = 0;
            for (auto& stage : stages)
                stage.allNotesOff();
        }

        const double cyclesPerSamplePerBeat = transport.bpm / (60.0 * sampleRate);
        const int lead = (int) std::lround ((leadMs - (double) params.shiftMs) * 0.001 * sampleRate);
        int nextNote = 0;

        for (int i = 0; i < numSamples; ++i)
        {
            // --- Disparos de esta muestra
            if (params.mode == TriggerMode::midi)
            {
                for (; nextNote < numNotes && notes[nextNote].offset <= i; ++nextNote)
                {
                    const auto& note = notes[nextNote];
                    for (int s = 0; s < numStages; ++s)
                    {
                        if (note.on)
                        {
                            stages[(size_t) s].noteOn();
                            stages[(size_t) s].trigger (1.0f - params.velocityDepth * (1.0f - note.velocity), params.stages[(size_t) s].position);
                        }
                        else
                            stages[(size_t) s].noteOff();
                    }
                }
            }
            else if (audioMode)
            {
                float monitor = 0.0f;
                if (params.detectFromMain || numSidechain == 0)
                {
                    for (int c = 0; c < numChannels; ++c)
                        monitor += channels[c][i];
                    monitor /= (float) std::max (1, numChannels);
                }
                else
                {
                    for (int c = 0; c < numSidechain; ++c)
                        monitor += sidechain[c][i];
                    monitor /= (float) numSidechain;
                }

                const Detection detection = detector.process (monitor);
                if (detection.fired && pendingCount < maxPending)
                    pending[(size_t) pendingCount++] = { std::max (0, lookahead - detection.onsetAge - lead), detector.level() };

                // Los disparos esperan hasta su momento en la línea de tiempo retrasada; entre tanto se mide la fuerza del golpe.
                for (int p = 0; p < pendingCount;)
                {
                    auto& item = pending[(size_t) p];
                    item.peak = std::max (item.peak, detector.level());
                    if (item.samplesLeft-- > 0)
                    {
                        ++p;
                        continue;
                    }
                    recentPeak = std::max (recentPeak, item.peak);
                    const float strength = recentPeak > 0.0f ? item.peak / recentPeak : 1.0f;
                    for (int s = 0; s < numStages; ++s)
                        stages[(size_t) s].trigger (1.0f - params.dynamicDepth * (1.0f - strength), params.stages[(size_t) s].position);
                    pending[(size_t) p] = pending[(size_t) --pendingCount];
                }
                recentPeak *= peakDecay;
            }

            // --- Ganancia de las cuatro etapas en serie
            float gain = 1.0f;
            for (int s = 0; s < numStages; ++s)
            {
                const auto& sp = params.stages[(size_t) s];
                const float mix = sp.on ? sp.mix : 0.0f;
                const auto& table = sp.shape >= customShapeIndex ? customTables[(size_t) s]
                                                                 : factoryTables[(size_t) std::max (0, sp.shape)];
                if (params.mode == TriggerMode::sync)
                    gain *= stages[(size_t) s].processSync (table, clock.phaseAt (i, sp.beatsPerCycle, sp.position), mix, sp.curve);
                else
                    gain *= stages[(size_t) s].processTriggered (table, cyclesPerSamplePerBeat / sp.beatsPerCycle, mix, sp.curve,
                                                                 params.mode == TriggerMode::midi && params.midiHold);
            }

            for (int c = 0; c < numChannels; ++c)
            {
                const float delayed = lookahead > 0 ? delays[(size_t) c].process (channels[c][i], lookahead) : channels[c][i];
                const float out = delayed * gain;
                channels[c][i] = std::isfinite (out) ? out : 0.0f;
            }
        }
        clock.endBlock (numSamples);
    }

private:
    struct PendingTrigger
    {
        int samplesLeft = 0;
        float peak = 0.0f;
    };
    static constexpr int maxPending = 16;

    // El golpe más fuerte reciente se olvida poco a poco (constante de 4 s): sirve de referencia para «fuerte» y «flojo».
    float peakDecay = 1.0f;

    double sampleRate = 48000.0;
    SyncClock clock;
    TransientDetector detector;
    TriggerMode lastMode = TriggerMode::sync;
    std::array<StageEngine, numStages> stages;
    std::array<ShapeTable, factory::count> factoryTables;
    std::array<ShapeTable, numStages> customTables;
    std::array<TableMailbox, numStages> mailboxes;
    std::array<DelayLine, maxChannels> delays;
    std::array<PendingTrigger, maxPending> pending;
    int pendingCount = 0;
    float recentPeak = 0.0f;
};
}
