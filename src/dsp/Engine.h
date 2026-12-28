// Motor de apeSCape: la única puerta entre el plugin (framework) y el DSP. No depende de JUCE.
//
// Cadena (Fase 7):
//   entrada ─► retardo de anticipación ─► alineación (giro de fase · polaridad · Delay)
//           ─► interacción (Spectra | RingMod) ─► etapas 1-3 (por banda si True Multiband) ─► etapa 4 ─► salida
//   sidechain ─► detector (disparo por audio) · Adaptive (corrección de fase golpe a golpe)
//             └► retardado igual que la entrada ─► Spectra · RingMod · medidor de correlación · captura de Auto
//                (kick y bajo tal como suenan a la salida, antes del Ceiling)
#pragma once

#include "adaptive/Adaptive.h"
#include "adaptive/PhaseLock.h"
#include "ceiling/Ceiling.h"
#include "core/DelayLine.h"
#include "core/StageEngine.h"
#include "detector/TransientDetector.h"
#include "multiband/Crossover.h"
#include "phase/Alignment.h"
#include "phase/Hilbert.h"
#include "phase/PhaseAnalysis.h"
#include "ringmod/RingMod.h"
#include "spectral/Spectra.h"
#include "stereo/Stereo.h"
#include "sync/SectionDepth.h"
#include "sync/SyncClock.h"

#include <array>

namespace ape
{
constexpr int numStages = 4;
constexpr int maxChannels = 2;
constexpr int customShapeIndex = factory::count;   // valor de StageParams::shape que elige la forma personalizada

enum class TriggerMode { sync = 0, midi, audio };
enum class Interaction { off = 0, adaptive, spectra, ringMod };
enum class DuckTarget { stereo = 0, mid, side };    // a qué parte de la señal se aplica el ducking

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

    SectionInput sections;         // cantidad de sidechain según la sección de la canción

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
    bool phaseLock = false;              // Adaptive engancha el subgrave a la fase del kick (cambia su tono durante el golpe)
    SpectraParams spectra;
    RingModParams ringMod;

    // True Multiband: etapa 1 = graves, 2 = medios, 3 = agudos, 4 = la suma
    bool multiband = false;
    float crossoverLowHz = 100.0f;
    float crossoverHighHz = 500.0f;
    CrossoverSlope slope = CrossoverSlope::db24;
    int soloBand = 0;              // 0 = ninguna, 1 = graves, 2 = medios, 3 = agudos

    // Salida (Fase 8), en este orden: destino del ducking, mezcla, nivel, Mono Maker y anchura, Ceiling
    DuckTarget duckTarget = DuckTarget::stereo;
    float mix = 1.0f;              // 0 = señal original (alineada en el tiempo), 1 = procesada
    float outputGainDb = 0.0f;
    StereoParams stereo;
    CeilingParams ceiling;
};

/** Lecturas para los medidores de la interfaz. Se actualizan una vez por bloque. */
struct MeterReadings
{
    float kickPeak = 0.0f;         // pico del sidechain en el último bloque, lineal
    float outputPeak = 0.0f;       // pico de muestra de la salida
    float outputTruePeak = 0.0f;   // pico real entre muestras (x4); solo si se ha pedido
    float ceilingReductionDb = 0.0f;
    float correlation = 0.0f;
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
        heardCapture.prepare (sampleRate);
        stereo.prepare (sampleRate);
        ceiling.prepare (sampleRate);
        for (auto& up : meterUp)
            up.prepare();
        wetMix = 1.0f;
        outputGain = 1.0f;
        heldKick = heldOut = heldTrue = 0.0f;
        for (auto& stage : stages)
            stage.prepare (sampleRate);
        sectionDepth.prepare (sampleRate);

        const int maxDelay = (int) std::ceil ((maxLookaheadMs + Adaptive::maxLookaheadMs) * 0.001 * sampleRate) + 2;
        sidechainDelay.prepare (maxDelay);
        for (int c = 0; c < maxChannels; ++c)
        {
            plainDelay[(size_t) c].prepare (maxDelay);
            iDelay[(size_t) c].prepare (maxDelay);
            qDelay[(size_t) c].prepare (maxDelay);
            hilbert[(size_t) c].prepare (sampleRate);
            alignDelay[(size_t) c].prepare (sampleRate, 21.0);
            analysisDelay[(size_t) c].prepare (sampleRate, 21.0);
            splitter[(size_t) c].prepare (sampleRate);
        }
        for (int i = 0; i < factory::count; ++i)
            factoryTables[(size_t) i].render (factory::shape (i));
        phaseLock.prepare (sampleRate, maxDelay);
        lockMix = 0.0f;
        lockAngle = 0.0;

        pendingCount = 0;
        recentPeak = 0.0f;
        peakDecay = (float) std::exp (-1.0 / (4.0 * sampleRate));
        fastSlew = (float) (1.0 / (0.002 * sampleRate));
        lockSlew = (float) (1.0 / (0.030 * sampleRate));
        angleStep = (float) (pi / (0.010 * sampleRate));
        currentAngle = 0.0f;
        rotationMix = 0.0f;
        polarity = 1.0f;
        cosAngle = 1.0f;
        sinAngle = 0.0f;
    }

    /** Hilo de la interfaz: entrega una forma personalizada nueva para una etapa. */
    void setCustomShape (int stage, const Shape& shape) noexcept { mailboxes[(size_t) stage].post (shape); }

    /** Hilo de la interfaz: lectura de la coherencia entre kick y bajo (-1..1) y captura para Auto (kick y bajo tal como
        suenan a la salida). */
    float correlation() const noexcept { return publishedCorrelation.load (std::memory_order_relaxed); }
    AlignCapture& heardAlignCapture() noexcept { return heardCapture; }
    int adaptiveCorrections() const noexcept { return adaptive.correctionCount(); }

    /** Aprender (hilo de la interfaz): pedir, anular, estado, y la tabla calculada (solo con el estado en `ready`). */
    void requestLearn (double beats, int bars) noexcept { adaptive.requestLearn (beats, bars); }
    void cancelLearn() noexcept { adaptive.cancelLearn(); }
    LearnState learnStatus() const noexcept { return adaptive.learnStatus(); }
    float learnFraction() const noexcept { return adaptive.learnFraction(); }
    bool buildLearnedTable (LearnedTable& table) noexcept { return adaptive.buildLearnedTable (table); }
    void setLearnedTable (const LearnedTable& table) noexcept { learnedMailbox.post (table); }
    int learnedUses() const noexcept { return adaptive.learnedUses(); }
    int learnedMisses() const noexcept { return adaptive.learnedMisses(); }
    int learnedUsability() const noexcept { return adaptive.learnedUsability(); }
    void resetLearnedCounters() noexcept { adaptive.resetLearnedCounters(); }

    /** Latencia algorítmica que hay que declarar al DAW con estos parámetros. Solo la añaden el modo Audio y Adaptive. */
    int latencySamples (const EngineParams& params) const noexcept
    {
        return audioLookahead (params) + adaptiveLookahead (params) + ceiling.latencySamples (params.ceiling);
    }

    /** Hilo de la interfaz: lecturas de los medidores. El pico real cuesta CPU y solo se calcula si se pide. */
    MeterReadings meters() const noexcept
    {
        return { publishedKickPeak.load (std::memory_order_relaxed), publishedOutPeak.load (std::memory_order_relaxed),
                 publishedTruePeak.load (std::memory_order_relaxed), publishedReduction.load (std::memory_order_relaxed),
                 publishedCorrelation.load (std::memory_order_relaxed) };
    }
    void requestTruePeak (bool wanted) noexcept { truePeakRequested.store (wanted, std::memory_order_relaxed); }

    /** Muestras no finitas que la protección de salida ha tenido que sustituir por cero. Debe ser siempre 0. */
    int nonFiniteCount() const noexcept { return nonFinite.load (std::memory_order_relaxed); }

    /** Procesa en el sitio. sidechain puede ser nullptr (numSidechain = 0). notes: ordenadas por offset. */
    void process (float* const* channels, int numChannels, const float* const* sidechain, int numSidechain, int numSamples,
                  const TransportInfo& transport, const EngineParams& params, const NoteEvent* notes = nullptr, int numNotes = 0) noexcept
    {
        clock.beginBlock (transport);
        numChannels = std::min (numChannels, maxChannels);
        for (int s = 0; s < numStages; ++s)
            mailboxes[(size_t) s].collect (customTables[(size_t) s]);
        learnedMailbox.collect (adaptive.learnedTable());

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
            phaseLock.reset();
            lockMix = 0.0f;
        }
        if (params.multiband)
            for (int c = 0; c < numChannels; ++c)
                splitter[(size_t) c].setCrossovers (params.crossoverLowHz, params.crossoverHighHz, params.slope);

        const double cyclesPerSamplePerBeat = transport.bpm / (60.0 * sampleRate);
        const int lead = (int) std::lround ((leadMs - (double) params.shiftMs) * 0.001 * sampleRate);
        const double alignSamples = std::clamp ((double) params.alignDelayMs, 0.0, 20.0) * 0.001 * sampleRate;     // con fracciones de muestra
        const float userAngle = params.phaseDegrees * (float) (pi / 180.0);
        const bool manualRotation = std::abs (std::remainder (params.phaseDegrees, 360.0f)) > 0.01f;
        const float polarityTarget = params.invert ? -1.0f : 1.0f;
        const bool splitTarget = numChannels == 2 && params.duckTarget != DuckTarget::stereo;
        const float outputGainTarget = std::pow (10.0f, std::clamp (params.outputGainDb, -24.0f, 12.0f) / 20.0f);
        const bool measureTruePeak = truePeakRequested.load (std::memory_order_relaxed);
        float kickPeak = 0.0f, blockPeak = 0.0f, blockTruePeak = 0.0f;
        stereo.setParams (params.stereo);
        int nextNote = 0;
        const bool moving = transport.playing && transport.hasPpq;
        sectionDepth.beginBlock (params.sections);
        auto spectraParams = params.spectra;
        auto ringParams = params.ringMod;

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

            // --- Cuánto sidechain pide la sección que sale ahora: escala las etapas y las cantidades de Spectra y RingMod
            const float depth = sectionDepth.process (moving ? clock.ppqAt (i - totalDelay) : transport.hasPpq ? transport.ppq : -1.0e9, cyclesPerSamplePerBeat, moving);
            spectraParams.amount = params.spectra.amount * depth;
            ringParams.amount = params.ringMod.amount * depth;

            // --- Ganancia de cada etapa
            float gains[numStages];
            for (int s = 0; s < numStages; ++s)
            {
                const auto& sp = params.stages[(size_t) s];
                const float mix = sp.on ? sp.mix * depth : 0.0f;
                const auto& table = sp.shape >= customShapeIndex ? customTables[(size_t) s]
                                                                 : factoryTables[(size_t) std::max (0, sp.shape)];
                gains[s] = params.mode == TriggerMode::sync
                               // lo que sale ahora es audio de hace `totalDelay` muestras: el reloj se mira en ese momento
                               ? stages[(size_t) s].processSync (table, clock.phaseAt (i - totalDelay, sp.beatsPerCycle, sp.position), mix, sp.curve)
                               : stages[(size_t) s].processTriggered (table, cyclesPerSamplePerBeat / sp.beatsPerCycle, mix, sp.curve,
                                                                      params.mode == TriggerMode::midi && params.midiHold);
            }

            // --- Giro de fase: solo se calcula si hace falta (o mientras se funde al apagarlo). Con Adaptive el bajo pasa siempre
            // por la red de fase: así su giro 0 y los giros que decide son la misma señal girada (sin conmutar con el bajo directo,
            // que en graves tiene otra fase).
            const bool rotationNeeded = manualRotation || adaptiveOn;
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
                monoI /= std::max (1, numChannels);
                monoQ /= std::max (1, numChannels);
                if (adaptiveOn)
                {
                    // Ganancia futura de la etapa 1 (la que manda en el bajo): conocida de antemano porque la forma es determinista.
                    const auto& sp = params.stages[0];
                    const float mix = sp.on ? sp.mix * depth : 0.0f;
                    const auto& table = sp.shape >= customShapeIndex ? customTables[0] : factoryTables[(size_t) std::max (0, sp.shape)];
                    const auto gainAhead = [&] (int ahead) -> float
                    {
                        if (params.mode == TriggerMode::sync)
                            return 1.0f - mix * (1.0f - table.at (warpPhase (clock.phaseAt (i - totalDelay + ahead, sp.beatsPerCycle, sp.position), sp.curve)));
                        return stages[0].peekTriggered (table, cyclesPerSamplePerBeat / sp.beatsPerCycle, ahead, mix, sp.curve);
                    };
                    // Adaptive analiza el bajo como se va a oír: con su polaridad y su Delay (girar, invertir y retrasar se pueden
                    // hacer en cualquier orden). Sin esto, con Ø puesto elegía justo el giro que más resta.
                    const double sign = params.invert ? -1.0 : 1.0;
                    const double heardI = sign * analysisDelay[0].process ((float) monoI, alignSamples);
                    const double heardQ = sign * analysisDelay[1].process ((float) monoQ, alignSamples);
                    MusicalTime now;
                    now.ppq = clock.ppqAt (i - totalDelay);
                    now.bpm = transport.bpm;
                    now.valid = transport.playing && transport.hasPpq;
                    // La ventana es todo lo que tarda la entrada en sonar (en modo Audio, también su anticipación).
                    angle = adaptive.process (kick, heardI, heardQ, totalDelay, manualRotation ? userAngle : 0.0f, gainAhead, gains[0], now);

                    // Phase lock: el subgrave de lo que sale (rama I de la red) sigue la fase del kick mientras suena. Corre siempre con
                    // Adaptive, para tener historia cuando se sube la cantidad.
                    phaseLock.push (kick, inPhase, numChannels);
                    const bool lockWanted = params.phaseLock;
                    // El enganche calcula su ángulo siempre (aunque esté apagado): al encenderlo, el subgrave gira hacia él en 30 ms.
                    // Forzarlo al de Adaptive al encender hacía que el lazo lo devolviera de golpe a la fase del kick a mitad del giro.
                    lockAngle = phaseLock.step (totalDelay, (int) std::lround (alignSamples), sign);
                    // Entrar y salir en 30 ms: apagarlo en mitad de un golpe con 2 ms daba un clic (medido en Ableton).
                    lockMix = std::clamp (lockMix + (lockWanted ? lockSlew : -lockSlew), 0.0f, 1.0f);
                }
                // El giro se desliza por el camino más corto, como mucho media vuelta en 10 ms: el bajo no pierde volumen a mitad
                // de camino (interpolar seno y coseno por separado lo vaciaba al girar 180°).
                currentAngle += std::clamp ((float) std::remainder (angle - currentAngle, 2.0 * pi), -angleStep, angleStep);
                cosAngle = std::cos (currentAngle);
                sinAngle = std::sin (currentAngle);
                if (! adaptiveOn || lockMix <= 0.0f)
                    lockOffset = 0.0;
                else
                {
                    // El ángulo del enganche se acerca al de Adaptive girando (camino corto, curva suave), no mezclando dos
                    // salidas: mezclar dos giros opuestos vaciaría el bajo a mitad de camino.
                    // La diferencia se sigue sin saltos: recalcular el camino corto en cada muestra la hacía saltar una vuelta
                    // entera al pasar por media vuelta en mitad del fundido (un clic medido en Ableton). Solo se reduce a ±media
                    // vuelta con el enganche entero, donde no cambia lo que suena.
                    lockOffset += std::remainder ((lockAngle - currentAngle) - lockOffset, 2.0 * pi);
                    if (lockMix >= 1.0f)
                        lockOffset = std::remainder (lockOffset, 2.0 * pi);
                    const double w = (double) lockMix * lockMix * (3.0 - 2.0 * lockMix);
                    const double heard = currentAngle + w * lockOffset;
                    lockCos = std::cos (heard);
                    lockSin = std::sin (heard);
                }
            }
            polarity += std::clamp (polarityTarget - polarity, -fastSlew, fastSlew);

            // --- Sidechain alineado con la salida, para Spectra, RingMod y el medidor
            const float alignedKick = totalDelay > 0 ? sidechainDelay.process (kick, totalDelay) : kick;
            if (spectraOn)
                spectra.analyse (alignedKick, spectraParams);
            else if (ringModOn)
                ringMod.setModulator (alignedKick, ringParams);

            float dry[maxChannels] = {}, ducked[maxChannels] = {}, unducked[maxChannels] = {};
            for (int c = 0; c < numChannels; ++c)
            {
                float y = totalDelay > 0 ? plainDelay[(size_t) c].process (channels[c][i], totalDelay) : channels[c][i];
                dry[c] = y;
                if (rotating)
                {
                    const float iDelayed = totalDelay > 0 ? iDelay[(size_t) c].process ((float) inPhase[c], totalDelay) : (float) inPhase[c];
                    const float qDelayed = totalDelay > 0 ? qDelay[(size_t) c].process ((float) quadrature[c], totalDelay) : (float) quadrature[c];
                    y += rotationMix * (cosAngle * iDelayed + sinAngle * qDelayed - y);
                    if (adaptiveOn && lockMix > 0.0f)
                    {
                        // El subgrave gira con el ángulo del enganche en vez del de Adaptive: Re{S (e^(i lock) - e^(i Adaptive))}.
                        const auto sub = phaseLock.sub (c, totalDelay);
                        const double re = sub.real(), im = sub.imag();
                        const double change = re * (lockCos - cosAngle) - im * (lockSin - sinAngle);
                        y += rotationMix * (float) change;
                    }
                    // Con Adaptive el bajo procesado pasa siempre por la red de fase: la parte original de la Mezcla también, sin
                    // girar, para que las dos sumen sin filtro de peine.
                    if (adaptiveOn)
                        dry[c] = iDelayed;
                }
                y *= polarity;
                // Siempre en la cadena: así tiene historia cuando se pide un retardo (no lee un búfer vacío) y puede
                // deslizar desde 0. Con 0 ms devuelve la muestra tal cual.
                y = alignDelay[(size_t) c].process (y, alignSamples);

                if (spectraOn)
                    y = spectra.processSample (y, c);
                else if (ringModOn)
                    y = ringMod.processSample (y, c);

                if (params.multiband)
                {
                    double low, mid, high;
                    splitter[(size_t) c].process (y, low, mid, high);
                    unducked[c] = (float) (params.soloBand == 1 ? low : params.soloBand == 2 ? mid : params.soloBand == 3 ? high : low + mid + high);
                    low *= gains[0];
                    mid *= gains[1];
                    high *= gains[2];
                    const double sum = params.soloBand == 1 ? low : params.soloBand == 2 ? mid : params.soloBand == 3 ? high : low + mid + high;
                    y = (float) sum * gains[3];
                }
                else
                {
                    unducked[c] = y;
                    y *= gains[0] * gains[1] * gains[2] * gains[3];
                }
                ducked[c] = y;
            }

            // --- Salida. Con todo en su valor neutro, la señal no pasa por ninguna operación.
            float out[maxChannels] = { ducked[0], ducked[1] };
            if (splitTarget)
            {
                // El ducking solo afecta al Mid o al Side; la otra parte se toma de la señal sin atenuar.
                const float duckedMid = 0.5f * (ducked[0] + ducked[1]), duckedSide = 0.5f * (ducked[0] - ducked[1]);
                const float cleanMid = 0.5f * (unducked[0] + unducked[1]), cleanSide = 0.5f * (unducked[0] - unducked[1]);
                const float m = params.duckTarget == DuckTarget::mid ? duckedMid : cleanMid;
                const float s = params.duckTarget == DuckTarget::mid ? cleanSide : duckedSide;
                out[0] = m + s;
                out[1] = m - s;
            }

            wetMix += std::clamp (std::clamp (params.mix, 0.0f, 1.0f) - wetMix, -fastSlew, fastSlew);
            outputGain += std::clamp (outputGainTarget - outputGain, -fastSlew, fastSlew);
            for (int c = 0; c < numChannels; ++c)
            {
                if (wetMix < 1.0f)
                    out[c] = dry[c] + wetMix * (out[c] - dry[c]);
                if (outputGain != 1.0f)
                    out[c] *= outputGain;
            }

            if (numChannels == 2 && ! stereo.isNeutral())
                stereo.process (out[0], out[1]);
            // Auto mide lo que suena: el kick del sidechain alineado y el bajo a la salida (con ducking, multibanda, mezcla,
            // Delay, polaridad y Fase), antes del Ceiling (que tiene su propia anticipación y solo toca los picos).
            const float heardBass = numChannels == 2 ? 0.5f * (out[0] + out[1]) : out[0];
            heardCapture.process (alignedKick, heardBass);
            meter.process (alignedKick, heardBass);        // la luz mide lo mismo que Auto: lo que suena
            ceiling.process (out, numChannels, params.ceiling);

            for (int c = 0; c < numChannels; ++c)
            {
                const bool finite = std::isfinite (out[c]);
                if (! finite)
                    nonFinite.fetch_add (1, std::memory_order_relaxed);
                const float value = finite ? out[c] : 0.0f;
                channels[c][i] = value;
                blockPeak = std::max (blockPeak, std::abs (value));
                if (measureTruePeak)
                {
                    double high[Oversampler4::factor];
                    meterUp[(size_t) c].up (value, high);
                    for (const double v : high)
                        blockTruePeak = std::max (blockTruePeak, (float) std::abs (v));
                }
            }
            kickPeak = std::max (kickPeak, std::abs (kick));
        }

        // Los picos se publican con caída lenta para que la interfaz, que mira unas 30 veces por segundo, no se los pierda.
        const float decay = (float) std::exp (-(double) numSamples / (0.3 * sampleRate));
        heldKick = std::max (kickPeak, heldKick * decay);
        heldOut = std::max (blockPeak, heldOut * decay);
        heldTrue = std::max (blockTruePeak, heldTrue * decay);
        publishedKickPeak.store (heldKick, std::memory_order_relaxed);
        publishedOutPeak.store (heldOut, std::memory_order_relaxed);
        publishedTruePeak.store (heldTrue, std::memory_order_relaxed);
        publishedReduction.store (std::min (ceiling.readReductionDb(), publishedReduction.load (std::memory_order_relaxed) * decay), std::memory_order_relaxed);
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
        double ms = std::clamp ((double) params.adaptiveLookaheadMs, 10.0, Adaptive::maxLookaheadMs);
        if (params.phaseLock)
            ms = std::max (ms, PhaseLock::requiredLookaheadMs);      // el enganche necesita ver el kick por delante
        return (int) std::lround (ms * 0.001 * sampleRate);
    }

    double sampleRate = 48000.0;
    SyncClock clock;
    TransientDetector detector;
    Adaptive adaptive;
    Spectra spectra;
    RingMod ringMod;
    CorrelationMeter meter;
    AlignCapture heardCapture;
    TriggerMode lastMode = TriggerMode::sync;
    bool adaptiveWasOn = false;

    std::array<StageEngine, numStages> stages;
    SectionDepth sectionDepth;
    std::array<ShapeTable, factory::count> factoryTables;
    std::array<ShapeTable, numStages> customTables;
    std::array<TableMailbox, numStages> mailboxes;

    DelayLine sidechainDelay;
    std::array<DelayLine, maxChannels> plainDelay, iDelay, qDelay;
    std::array<HilbertNetwork, maxChannels> hilbert;
    std::array<GlidingDelay, maxChannels> alignDelay, analysisDelay;     // analysisDelay: I y Q del bajo para Adaptive
    PhaseLock phaseLock;
    float lockMix = 0.0f;
    double lockAngle = 0.0, lockOffset = 0.0, lockCos = 1.0, lockSin = 0.0;
    LearnedMailbox learnedMailbox;
    std::array<ThreeBandSplitter, maxChannels> splitter;

    std::array<PendingTrigger, maxPending> pending;
    int pendingCount = 0;
    float recentPeak = 0.0f, peakDecay = 1.0f;      // el golpe más fuerte reciente, referencia de «fuerte» y «flojo»
    float fastSlew = 1.0f, lockSlew = 1.0f, angleStep = 1.0f, currentAngle = 0.0f, rotationMix = 0.0f, polarity = 1.0f, cosAngle = 1.0f, sinAngle = 0.0f;
    std::atomic<float> publishedCorrelation { 0.0f };

    // Salida y medidores
    StereoProcessor stereo;
    Ceiling ceiling;
    std::array<Oversampler4, maxChannels> meterUp;
    float wetMix = 1.0f, outputGain = 1.0f, heldKick = 0.0f, heldOut = 0.0f, heldTrue = 0.0f;
    std::atomic<float> publishedKickPeak { 0.0f }, publishedOutPeak { 0.0f }, publishedTruePeak { 0.0f }, publishedReduction { 0.0f };
    std::atomic<bool> truePeakRequested { false };
    std::atomic<int> nonFinite { 0 };
};
}
