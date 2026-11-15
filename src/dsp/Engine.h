// Motor de apeSCape: la única puerta entre el plugin (framework) y el DSP.
// PROTOTIPO DE FASE 5: cuatro etapas en serie con disparo Sync y un retardo de anticipación opcional
// para comprobar la compensación de latencia del DAW. No depende de JUCE.
#pragma once

#include "core/DelayLine.h"
#include "core/StageEngine.h"
#include "sync/SyncClock.h"

#include <array>

namespace ape
{
constexpr int numStages = 4;
constexpr int maxChannels = 2;

struct StageParams
{
    bool on = false;
    float mix = 0.0f;              // 0..1
    double beatsPerCycle = 1.0;    // negras por ciclo
    double position = 0.0;         // desplazamiento del ciclo, en ciclos
};

struct EngineParams
{
    std::array<StageParams, numStages> stages;
    bool lookahead = false;        // solo prototipo: activa el retardo de anticipación
};

class Engine
{
public:
    static constexpr double lookaheadMs = 8.0;

    void prepare (double newSampleRate, int /*maxBlockSize*/)
    {
        sampleRate = newSampleRate;
        clock.prepare (sampleRate);
        lookaheadSamples = (int) std::lround (lookaheadMs * 0.001 * sampleRate);
        for (auto& stage : stages)
            stage.prepare (sampleRate);
        for (auto& delay : delays)
            delay.prepare (lookaheadSamples);
        for (auto& table : tables)
            table.render (factory::clasica());
    }

    /** Latencia algorítmica que hay que declarar al DAW con estos parámetros. */
    int latencySamples (const EngineParams& params) const noexcept { return params.lookahead ? lookaheadSamples : 0; }

    /** Procesa en el sitio. channels: punteros a `numChannels` canales de `numSamples` muestras. */
    void process (float* const* channels, int numChannels, int numSamples, const TransportInfo& transport, const EngineParams& params) noexcept
    {
        clock.beginBlock (transport);
        const int delaySamples = params.lookahead ? lookaheadSamples : 0;
        numChannels = std::min (numChannels, maxChannels);

        for (int i = 0; i < numSamples; ++i)
        {
            float gain = 1.0f;
            for (int s = 0; s < numStages; ++s)
            {
                const auto& sp = params.stages[(size_t) s];
                const float mix = sp.on ? sp.mix : 0.0f;
                gain *= stages[(size_t) s].process (tables[(size_t) s], clock.phaseAt (i, sp.beatsPerCycle, sp.position), mix);
            }

            for (int c = 0; c < numChannels; ++c)
            {
                const float delayed = delaySamples > 0 ? delays[(size_t) c].process (channels[c][i], delaySamples) : channels[c][i];
                const float out = delayed * gain;
                channels[c][i] = std::isfinite (out) ? out : 0.0f;
            }
        }
        clock.endBlock (numSamples);
    }

private:
    double sampleRate = 48000.0;
    int lookaheadSamples = 0;
    SyncClock clock;
    std::array<StageEngine, numStages> stages;
    std::array<ShapeTable, numStages> tables;
    std::array<DelayLine, maxChannels> delays;
};
}
