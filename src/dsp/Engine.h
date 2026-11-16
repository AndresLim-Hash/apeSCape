// Motor de apeSCape: la única puerta entre el plugin (framework) y el DSP. No depende de JUCE.
//
// Cadena (Fase 7):
//   entrada ─► retardo de anticipación ─► alineación (giro de fase · polaridad · Delay)
//           ─► interacción (Spectra | RingMod) ─► etapas 1-3 (por banda si True Multiband) ─► etapa 4 ─► salida
//   sidechain ─► detector (disparo por audio) · Adaptive · captura para Auto
//             └► retardado igual que la entrada ─► Spectra · RingMod · medidor de correlación
#pragma once

#include "adaptive/Adaptive.h"
#include "core/DelayLine.h"
#include "core/StageEngine.h"
#include "detector/TransientDetector.h"
#include "multiband/Crossover.h"
#include "phase/Alignment.h"
#include "phase/Hilbert.h"
#include "ringmod/RingMod.h"
#include "spectral/Spectra.h"
#include "sync/SyncClock.h"

#include <array>

namespace ape
{
constexpr int numStages = 4;
constexpr int maxChannels = 2;
constexpr int customShapeIndex = factory::count;   // valor de StageParams::shape que elige la forma personalizada

enum class TriggerMode { sync = 0, midi, audio };
enum class Interaction { off = 0, adaptive, spectra, ringMod };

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
    float lookaheadMs = 5.0f;      // anticipación: es la latencia del modo Audio
    float shiftMs = 0.0f;          // adelanta (-) o retrasa (+) cada disparo
    float dynamicDepth = 0.0f;     // 0..1: cuánto reduce la profundidad un golpe flojo

    // Alineación
    float alignDelayMs = 0.0f;     // 0..20: retraso musical del bajo procesado (no se declara al DAW)
    float phaseDegrees = 0.0f;     // 0..360
    bool invert = false;

    // Interacción (excluyentes)
    Interaction interaction = Interaction::off;
    float adaptiveLookaheadMs = 100.0f;  // latencia del modo Adaptive
    SpectraParams spectra;
    RingModParams ringMod;

    // True Multiband: etapa 1 = graves, 2 = medios, 3 = agudos, 4 = la suma
    bool multiband = false;
    float crossoverLowHz = 100.0f;
    float crossoverHighHz = 500.0f;
    CrossoverSlope slope = CrossoverSlope::db24;
    int soloBand = 0;              // 0 = ninguna, 1 = graves, 2 = medios, 3 = agudos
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
        adaptive.prepare (sampleRate);
        spectra.prepare (sampleRate);
        ringMod.prepare (sampleRate);
        meter.prepare (sampleRate);
        capture.prepare (sampleRate);
        for (auto& stage : stages)
            stage.prepare (sampleRate);

        const int maxDelay = (int) std::ceil ((maxLookaheadMs + Adaptive::maxLookaheadMs) * 0.001 * sampleRate) + 2;
        sidechainDelay.prepare (maxDelay);
        for (int c = 0; c < maxChannels; ++c)
        {
            plainDelay[(size_t) c].prepare (maxDelay);
            iDelay[(size_t) c].prepare (maxDelay);
            qDelay[(size_t) c].prepare (maxDelay);
            hilbert[(size_t) c].prepare (sampleRate);
            alignDelay[(size_t) c].prepare (sampleRate, 21.0);
            splitter[(size_t) c].prepare (sampleRate);
        }
        for (int i = 0; i < factory::count; ++i)
            factoryTables[(size_t) i].render (factory::shape (i));

        pendingCount = 0;
        recentPeak = 0.0f;
        peakDecay = (float) std::exp (-1.0 / (4.0 * sampleRate));
        fastSlew = (float) (1.0 / (0.002 * sampleRate));
        rotationCoef = (float) (1.0 - std::exp (-1.0 / (0.0007 * sampleRate)));
        rotationMix = 0.0f;
        polarity = 1.0f;
        cosAngle = 1.0f;
        sinAngle = 0.0f;
    }

    /** Hilo de la interfaz: entrega una forma personalizada nueva para una etapa. */
    void setCustomShape (int stage, const Shape& shape) noexcept { mailboxes[(size_t) stage].post (shape); }

    /** Hilo de la interfaz: lectura de la coherencia entre kick y bajo (-1..1) y captura para el ajuste automático. */
    float correlation() const noexcept { return publishedCorrelation.load (std::memory_order_relaxed); }
    AlignCapture& alignCapture() noexcept { return capture; }
    int adaptiveCorrections() const noexcept { return adaptive.correctionCount(); }

    /** Latencia algorítmica que hay que declarar al DAW con estos parámetros. Solo la añaden el modo Audio y Adaptive. */
    int latencySamples (const EngineParams& params) const noexcept { return audioLookahead (params) + adaptiveLookahead (params); }

    /** Procesa en el sitio. sidechain puede ser nullptr (numSidechain = 0). notes: ordenadas por offset. */
    void process (float* const* channels, int numChannels, const float* const* sidechain, int numSidechain, int numSamples,
                  const TransportInfo& transport, const EngineParams& params, const NoteEvent* notes = nullptr, int numNotes = 0) noexcept
    {
        clock.beginBlock (transport);
        numChannels = std::min (numChannels, maxChannels);
        for (int s = 0; s < numStages; ++s)
            mailboxes[(size_t) s].collect (customTables[(size_t) s]);

        const bool audioMode = params.mode == TriggerMode::audio;
        const bool adaptiveOn = params.interaction == Interaction::adaptive;
        const bool spectraOn = params.interaction == Interaction::spectra;
        const bool ringModOn = params.interaction == Interaction::ringMod;
        const int lookahead = audioLookahead (params);
        const int adaptiveWindow = adaptiveLookahead (params);
        const int totalDelay = lookahead + adaptiveWindow;

        if (audioMode)
            detector.setParams (params.detector);
        if (params.mode != lastMode)
        {
            lastMode = params.mode;
            pendingCount = 0;
            for (auto& stage : stages)
                stage.allNotesOff();
        }
        if (adaptiveOn != adaptiveWasOn)
        {
            adaptiveWasOn = adaptiveOn;
            adaptive.reset();
        }
        if (params.multiband)
            for (int c = 0; c < numChannels; ++c)
                splitter[(size_t) c].setCrossovers (params.crossoverLowHz, params.crossoverHighHz, params.slope);

        const double cyclesPerSamplePerBeat = transport.bpm / (60.0 * sampleRate);
        const int lead = (int) std::lround ((leadMs - (double) params.shiftMs) * 0.001 * sampleRate);
        const int alignSamples = (int) std::lround (std::clamp (params.alignDelayMs, 0.0f, 20.0f) * 0.001f * (float) sampleRate);
        const float userAngle = params.phaseDegrees * (float) (pi / 180.0);
        const bool manualRotation = std::abs (std::remainder (params.phaseDegrees, 360.0f)) > 0.01f;
        const float polarityTarget = params.invert ? -1.0f : 1.0f;
        int nextNote = 0;

        for (int i = 0; i < numSamples; ++i)
        {
            float kick = 0.0f, mono = 0.0f;
            for (int c = 0; c < numSidechain; ++c)
                kick += sidechain[c][i];
            if (numSidechain > 0)
                kick /= (float) numSidechain;
            for (int c = 0; c < numChannels; ++c)
                mono += channels[c][i];
            mono /= (float) std::max (1, numChannels);
            capture.process (kick, mono);

            // --- Disparos. Todo lo que sale va retrasado `totalDelay`, así que los disparos esperan lo mismo.
            if (params.mode == TriggerMode::midi)
            {
                for (; nextNote < numNotes && notes[nextNote].offset <= i; ++nextNote)
                    if (pendingCount < maxPending)
                        pending[(size_t) pendingCount++] = { adaptiveWindow, 1.0f - params.velocityDepth * (1.0f - notes[nextNote].velocity),
                                                             notes[nextNote].on ? PendingKind::noteOn : PendingKind::noteOff };
            }
            else if (audioMode)
            {
                const Detection detection = detector.process (params.detectFromMain || numSidechain == 0 ? mono : kick);
                if (detection.fired && pendingCount < maxPending)
                    pending[(size_t) pendingCount++] = { std::max (0, lookahead - detection.onsetAge - lead) + adaptiveWindow, detector.level(), PendingKind::hit };
                recentPeak *= peakDecay;
            }

            for (int p = 0; p < pendingCount;)
            {
                auto& item = pending[(size_t) p];
                if (item.kind == PendingKind::hit)
                    item.value = std::max (item.value, detector.level());      // mientras espera se mide la fuerza del golpe
                if (item.samplesLeft-- > 0)
                {
                    ++p;
                    continue;
                }

                float depth = item.value;
                if (item.kind == PendingKind::hit)
                {
                    recentPeak = std::max (recentPeak, item.value);
                    depth = 1.0f - params.dynamicDepth * (1.0f - (recentPeak > 0.0f ? item.value / recentPeak : 1.0f));
                }
                for (int s = 0; s < numStages; ++s)
                {
                    if (item.kind == PendingKind::noteOff)
                    {
                        stages[(size_t) s].noteOff();
                        continue;
                    }
                    if (item.kind == PendingKind::noteOn)
                        stages[(size_t) s].noteOn();
                    stages[(size_t) s].trigger (depth, params.stages[(size_t) s].position);
                }
                pending[(size_t) p] = pending[(size_t) --pendingCount];
            }

            // --- Ganancia de cada etapa
            float gains[numStages];
            for (int s = 0; s < numStages; ++s)
            {
                const auto& sp = params.stages[(size_t) s];
                const float mix = sp.on ? sp.mix : 0.0f;
                const auto& table = sp.shape >= customShapeIndex ? customTables[(size_t) s]
                                                                 : factoryTables[(size_t) std::max (0, sp.shape)];
                gains[s] = params.mode == TriggerMode::sync
                               // lo que sale ahora es audio de hace `totalDelay` muestras: el reloj se mira en ese momento
                               ? stages[(size_t) s].processSync (table, clock.phaseAt (i - totalDelay, sp.beatsPerCycle, sp.position), mix, sp.curve)
                               : stages[(size_t) s].processTriggered (table, cyclesPerSamplePerBeat / sp.beatsPerCycle, mix, sp.curve,
                                                                      params.mode == TriggerMode::midi && params.midiHold);
            }

            // --- Giro de fase: solo se calcula si hace falta (o mientras se funde al apagarlo)
            // Con Adaptive la red corre siempre (alimenta el análisis), pero el bajo solo pasa por ella si hay giro manual o corrección.
            const bool rotationNeeded = manualRotation || (adaptiveOn && adaptive.isCorrecting());
            rotationMix = std::clamp (rotationMix + (rotationNeeded ? fastSlew : -fastSlew), 0.0f, 1.0f);
            const bool rotating = rotationMix > 0.0f || adaptiveOn;
            double inPhase[maxChannels] = {}, quadrature[maxChannels] = {};
            float angle = userAngle;
            if (rotating)
            {
                double monoI = 0.0, monoQ = 0.0;
                for (int c = 0; c < numChannels; ++c)
                {
                    hilbert[(size_t) c].process (channels[c][i], inPhase[c], quadrature[c]);
                    monoI += inPhase[c];
                    monoQ += quadrature[c];
                }
                if (adaptiveOn)
                {
                    // Ganancia futura de la etapa 1 (la que manda en el bajo): conocida de antemano porque la forma es determinista.
                    const auto& sp = params.stages[0];
                    const float mix = sp.on ? sp.mix : 0.0f;
                    const auto& table = sp.shape >= customShapeIndex ? customTables[0] : factoryTables[(size_t) std::max (0, sp.shape)];
                    const auto gainAhead = [&] (int ahead) -> float
                    {
                        if (params.mode == TriggerMode::sync)
                            return 1.0f - mix * (1.0f - table.at (warpPhase (clock.phaseAt (i - totalDelay + ahead, sp.beatsPerCycle, sp.position), sp.curve)));
                        return stages[0].peekTriggered (table, cyclesPerSamplePerBeat / sp.beatsPerCycle, ahead, mix, sp.curve);
                    };
                    angle = adaptive.process (kick, mono, monoI / std::max (1, numChannels), monoQ / std::max (1, numChannels), adaptiveWindow, gains[0],
                                              manualRotation ? userAngle : 0.0f, gainAhead);
                }
                cosAngle += rotationCoef * (std::cos (angle) - cosAngle);
                sinAngle += rotationCoef * (std::sin (angle) - sinAngle);
            }
            polarity += std::clamp (polarityTarget - polarity, -fastSlew, fastSlew);

            // --- Sidechain alineado con la salida, para Spectra, RingMod y el medidor
            const float alignedKick = totalDelay > 0 ? sidechainDelay.process (kick, totalDelay) : kick;
            if (spectraOn)
                spectra.analyse (alignedKick, params.spectra);
            else if (ringModOn)
                ringMod.setModulator (alignedKick, params.ringMod);

            float alignedMono = 0.0f;
            for (int c = 0; c < numChannels; ++c)
            {
                float y = totalDelay > 0 ? plainDelay[(size_t) c].process (channels[c][i], totalDelay) : channels[c][i];
                if (rotating)
                {
                    const float rotated = cosAngle * (totalDelay > 0 ? iDelay[(size_t) c].process ((float) inPhase[c], totalDelay) : (float) inPhase[c])
                                        + sinAngle * (totalDelay > 0 ? qDelay[(size_t) c].process ((float) quadrature[c], totalDelay) : (float) quadrature[c]);
                    y += rotationMix * (rotated - y);
                }
                y *= polarity;
                if (alignSamples > 0 || alignActive)
                    y = alignDelay[(size_t) c].process (y, alignSamples);
                alignedMono += y;

                if (spectraOn)
                    y = spectra.processSample (y, c);
                else if (ringModOn)
                    y = ringMod.processSample (y, c);

                if (params.multiband)
                {
                    double low, mid, high;
                    splitter[(size_t) c].process (y, low, mid, high);
                    low *= gains[0];
                    mid *= gains[1];
                    high *= gains[2];
                    const double sum = params.soloBand == 1 ? low : params.soloBand == 2 ? mid : params.soloBand == 3 ? high : low + mid + high;
                    y = (float) sum * gains[3];
                }
                else
                    y *= gains[0] * gains[1] * gains[2] * gains[3];

                channels[c][i] = std::isfinite (y) ? y : 0.0f;
            }
            alignActive = alignActive || alignSamples > 0;     // una vez usado sigue en la cadena, para poder fundir de vuelta a 0
            meter.process (alignedKick, alignedMono / (float) std::max (1, numChannels));
        }

        publishedCorrelation.store (meter.value(), std::memory_order_relaxed);
        clock.endBlock (numSamples);
    }

private:
    enum class PendingKind { hit, noteOn, noteOff };
    struct PendingTrigger
    {
        int samplesLeft = 0;
        float value = 0.0f;        // golpe: pico medido. Nota: profundidad según velocity
        PendingKind kind = PendingKind::hit;
    };
    static constexpr int maxPending = 64;

    int audioLookahead (const EngineParams& params) const noexcept
    {
        if (params.mode != TriggerMode::audio)
            return 0;
        return (int) std::lround (std::clamp ((double) params.lookaheadMs, 0.0, maxLookaheadMs) * 0.001 * sampleRate);
    }

    int adaptiveLookahead (const EngineParams& params) const noexcept
    {
        if (params.interaction != Interaction::adaptive)
            return 0;
        return (int) std::lround (std::clamp ((double) params.adaptiveLookaheadMs, 10.0, Adaptive::maxLookaheadMs) * 0.001 * sampleRate);
    }

    double sampleRate = 48000.0;
    SyncClock clock;
    TransientDetector detector;
    Adaptive adaptive;
    Spectra spectra;
    RingMod ringMod;
    CorrelationMeter meter;
    AlignCapture capture;
    TriggerMode lastMode = TriggerMode::sync;
    bool adaptiveWasOn = false, alignActive = false;

    std::array<StageEngine, numStages> stages;
    std::array<ShapeTable, factory::count> factoryTables;
    std::array<ShapeTable, numStages> customTables;
    std::array<TableMailbox, numStages> mailboxes;

    DelayLine sidechainDelay;
    std::array<DelayLine, maxChannels> plainDelay, iDelay, qDelay;
    std::array<HilbertNetwork, maxChannels> hilbert;
    std::array<FadingDelay, maxChannels> alignDelay;
    std::array<ThreeBandSplitter, maxChannels> splitter;

    std::array<PendingTrigger, maxPending> pending;
    int pendingCount = 0;
    float recentPeak = 0.0f, peakDecay = 1.0f;      // el golpe más fuerte reciente, referencia de «fuerte» y «flojo»
    float fastSlew = 1.0f, rotationCoef = 1.0f, rotationMix = 0.0f, polarity = 1.0f, cosAngle = 1.0f, sinAngle = 0.0f;
    std::atomic<float> publishedCorrelation { 0.0f };
};
}
