#include "PluginProcessor.h"
#include "../ui/PluginEditor.h"

namespace
{
// Los identificadores de parámetro son contrato con los proyectos guardados: no se renombran nunca.
juce::String stageId (int stage, const char* name) { return "s" + juce::String (stage + 1) + "_" + name; }

// Los textos con acentos pasan por text(): un literal estrecho se leería como Latin-1.
juce::String text (const char* utf8) { return juce::String::fromUTF8 (utf8); }

struct Rate { const char* name; double beats; };
constexpr Rate rates[] = {
    { "2/1", 8.0 },  { "1/1", 4.0 },
    { "1/2", 2.0 },  { "1/2 P", 3.0 },    { "1/2 T", 4.0 / 3.0 },
    { "1/4", 1.0 },  { "1/4 P", 1.5 },    { "1/4 T", 2.0 / 3.0 },
    { "1/8", 0.5 },  { "1/8 P", 0.75 },   { "1/8 T", 1.0 / 3.0 },
    { "1/16", 0.25 }, { "1/16 P", 0.375 }, { "1/16 T", 1.0 / 6.0 },
    { "1/32", 0.125 }
};
constexpr int defaultRate = 5;   // 1/4

using Float = juce::AudioParameterFloat;
using Choice = juce::AudioParameterChoice;
using Bool = juce::AudioParameterBool;
using Range = juce::NormalisableRange<float>;

juce::ParameterID id (const juce::String& name) { return { name, 1 }; }

std::unique_ptr<Float> floatParam (const juce::String& paramId, const juce::String& name, Range range, float def, const char* unit = "")
{
    // El valor se escribe ya con su unidad y con los decimales justos (y en kHz a partir de 1000 Hz).
    const juce::String u = text (unit);
    const auto toText = [u] (float v, int)
    {
        if (u == "Hz" && v >= 1000.0f)
            return juce::String (v / 1000.0f, 2) + " kHz";
        const bool whole = u == "%" || u == "Hz" || u == juce::String::fromUTF8 ("°");
        return (whole && std::abs (v) >= 10.0f ? juce::String (juce::roundToInt (v)) : juce::String (v, std::abs (v) < 10.0f ? 2 : 1))
               + (u.isNotEmpty() ? " " + u : juce::String());
    };
    const auto fromText = [] (const juce::String& s)
    {
        const float v = s.retainCharacters ("0123456789.,-").replaceCharacter (',', '.').getFloatValue();
        return s.containsIgnoreCase ("k") ? v * 1000.0f : v;
    };
    return std::make_unique<Float> (id (paramId), name, range, def,
                                    juce::AudioParameterFloatAttributes().withStringFromValueFunction (toText).withValueFromStringFunction (fromText));
}

Range skewed (float lo, float hi, float centre)
{
    Range range (lo, hi, 0.1f);
    range.setSkewForCentre (centre);
    return range;
}
}

const juce::StringArray& ApeScapeProcessor::rateNames()
{
    static const juce::StringArray names = []
    {
        juce::StringArray list;
        for (const auto& rate : rates)
            list.add (rate.name);
        return list;
    }();
    return names;
}

double ApeScapeProcessor::rateBeats (int index)
{
    return rates[juce::jlimit (0, (int) std::size (rates) - 1, index)].beats;
}

juce::AudioProcessorValueTreeState::ParameterLayout ApeScapeProcessor::createLayout()
{
    juce::AudioProcessorValueTreeState::ParameterLayout layout;

    juce::StringArray shapeNames;
    for (int i = 0; i < ape::factory::count; ++i)
        shapeNames.add (text (ape::factory::name (i)));
    shapeNames.add ("Personalizada");

    for (int s = 0; s < ape::numStages; ++s)
    {
        const auto label = "Etapa " + juce::String (s + 1) + " ";
        layout.add (std::make_unique<Bool> (id (stageId (s, "on")), label + "Activa", s == 0));
        layout.add (floatParam (stageId (s, "mix"), label + "Mix", Range (0.0f, 100.0f, 0.01f), s == 0 ? 100.0f : 0.0f, "%"));
        layout.add (std::make_unique<Choice> (id (stageId (s, "rate")), label + text ("División"), rateNames(), defaultRate));
        layout.add (floatParam (stageId (s, "pos"), label + text ("Posición"), Range (-1.0f, 1.0f, 0.0001f), 0.0f));
        layout.add (std::make_unique<Choice> (id (stageId (s, "shape")), label + "Forma", shapeNames, 0));
        layout.add (floatParam (stageId (s, "curve"), label + "Curva", Range (-100.0f, 100.0f, 0.01f), 0.0f, "%"));
    }

    layout.add (std::make_unique<Choice> (id ("trigger_mode"), "Disparo", juce::StringArray { "Sync", "MIDI", "Audio" }, 0));
    layout.add (floatParam ("midi_vel", "MIDI Velocity a profundidad", Range (0.0f, 100.0f, 0.01f), 0.0f, "%"));
    layout.add (std::make_unique<Bool> (id ("midi_hold"), "MIDI Mantener nota", false));

    layout.add (std::make_unique<Choice> (id ("det_algo"), "Detector Algoritmo", juce::StringArray { text ("Clásico"), "Complejo", "Denso" }, 0));
    layout.add (std::make_unique<Choice> (id ("det_source"), "Detector Fuente", juce::StringArray { "Sidechain", "Entrada principal" }, 0));
    layout.add (floatParam ("det_sens", "Detector Sensibilidad", Range (0.0f, 100.0f, 0.01f), 50.0f, "%"));
    layout.add (floatParam ("det_thresh", "Detector Umbral", Range (-80.0f, 0.0f, 0.1f), -40.0f, "dB"));
    layout.add (floatParam ("det_hpf", "Detector Paso alto", skewed (10.0f, 2000.0f, 150.0f), 30.0f, "Hz"));
    layout.add (floatParam ("det_lpf", "Detector Paso bajo", skewed (100.0f, 20000.0f, 1500.0f), 250.0f, "Hz"));
    layout.add (floatParam ("det_minint", text ("Detector Separación mínima"), skewed (2.0f, 250.0f, 40.0f), 30.0f, "ms"));
    layout.add (floatParam ("det_group", "Detector Agrupar ataques", Range (0.0f, 80.0f, 0.1f), 25.0f, "ms"));
    layout.add (floatParam ("det_shift", "Detector Desplazar", Range (-4.0f, 4.0f, 0.01f), 0.0f, "ms"));
    layout.add (floatParam ("det_look", text ("Detector Anticipación"), Range (0.0f, 8.0f, 0.01f), 5.0f, "ms"));
    layout.add (floatParam ("det_dyn", text ("Detector Profundidad según golpe"), Range (0.0f, 100.0f, 0.01f), 0.0f, "%"));

    // Fase 7. El orden coincide con el enum Extra de la cabecera.
    layout.add (floatParam ("align_delay", text ("Alineación Delay"), Range (0.0f, 20.0f, 0.01f), 0.0f, "ms"));
    layout.add (floatParam ("align_phase", text ("Alineación Fase"), Range (0.0f, 360.0f, 0.1f), 0.0f, "°"));
    layout.add (std::make_unique<Bool> (id ("align_invert"), text ("Alineación Invertir polaridad"), false));
    layout.add (std::make_unique<Bool> (id ("align_auto"), text ("Alineación Auto (pulsar)"), false));
    layout.add (std::make_unique<Choice> (id ("interaction"), text ("Interacción"), juce::StringArray { "Apagada", "Adaptive", "Spectra", "RingMod" }, 0));
    layout.add (floatParam ("adapt_look", text ("Adaptive Anticipación"), Range (20.0f, 200.0f, 0.1f), 100.0f, "ms"));
    layout.add (floatParam ("spec_amount", "Spectra Cantidad", Range (0.0f, 100.0f, 0.01f), 50.0f, "%"));
    layout.add (floatParam ("spec_maxcut", text ("Spectra Corte máximo"), Range (6.0f, 36.0f, 0.1f), 24.0f, "dB"));
    layout.add (floatParam ("spec_release", text ("Spectra Recuperación"), skewed (10.0f, 1000.0f, 120.0f), 120.0f, "ms"));
    layout.add (floatParam ("spec_thresh", "Spectra Umbral", Range (-80.0f, -20.0f, 0.1f), -50.0f, "dB"));
    layout.add (floatParam ("spec_focus", "Spectra Foco hasta", skewed (60.0f, 20000.0f, 1000.0f), 20000.0f, "Hz"));
    layout.add (floatParam ("spec_smooth", "Spectra Suavizado", Range (0.0f, 100.0f, 0.01f), 30.0f, "%"));
    layout.add (std::make_unique<Choice> (id ("ring_type"), "RingMod Tipo", juce::StringArray { "Amplitud", "Anillo" }, 0));
    layout.add (floatParam ("ring_amount", "RingMod Cantidad", Range (0.0f, 100.0f, 0.01f), 50.0f, "%"));
    layout.add (floatParam ("ring_smooth", "RingMod Suave", Range (0.0f, 100.0f, 0.01f), 0.0f, "%"));
    layout.add (floatParam ("ring_sens", "RingMod Sensibilidad", Range (0.0f, 100.0f, 0.01f), 50.0f, "%"));
    layout.add (std::make_unique<Bool> (id ("mb_on"), "True Multiband", false));
    layout.add (floatParam ("mb_low", "Multibanda Cruce 1", skewed (25.0f, 12700.0f, 560.0f), 100.0f, "Hz"));
    layout.add (floatParam ("mb_high", "Multibanda Cruce 2", skewed (31.5f, 16000.0f, 710.0f), 500.0f, "Hz"));
    layout.add (std::make_unique<Choice> (id ("mb_slope"), "Multibanda Pendiente", juce::StringArray { "6 dB/oct", "12 dB/oct", "24 dB/oct", "48 dB/oct" }, 2));
    layout.add (std::make_unique<Choice> (id ("mb_solo"), "Multibanda Escuchar banda", juce::StringArray { "Todas", "Graves", "Medios", "Agudos" }, 0));

    // Fase 8: salida.
    layout.add (std::make_unique<Choice> (id ("duck_target"), "Ducking sobre", juce::StringArray { text ("Estéreo"), "Solo Mid", "Solo Side" }, 0));
    layout.add (floatParam ("mix", "Mezcla Dry/Wet", Range (0.0f, 100.0f, 0.01f), 100.0f, "%"));
    layout.add (floatParam ("out_gain", "Nivel de salida", Range (-24.0f, 12.0f, 0.01f), 0.0f, "dB"));
    layout.add (std::make_unique<Bool> (id ("mono_on"), "Mono Maker", false));
    layout.add (floatParam ("mono_hz", "Mono Maker Frecuencia", Range (20.0f, 300.0f, 0.1f), 120.0f, "Hz"));
    layout.add (std::make_unique<Choice> (id ("mono_slope"), "Mono Maker Pendiente", juce::StringArray { "6 dB/oct", "12 dB/oct", "24 dB/oct" }, 0));
    layout.add (floatParam ("width", text ("Anchura estéreo"), Range (0.0f, 200.0f, 0.01f), 100.0f, "%"));
    layout.add (std::make_unique<Choice> (id ("ceil_mode"), "Ceiling", juce::StringArray { "Apagado", "Limitador", "Clip suave", "Clip duro" }, 0));
    layout.add (floatParam ("ceil_level", "Ceiling Techo", Range (-12.0f, 0.0f, 0.01f), 0.0f, "dB"));
    layout.add (floatParam ("ceil_soft", "Ceiling Suavidad del clip", Range (0.0f, 100.0f, 0.01f), 50.0f, "%"));
    layout.add (floatParam ("ceil_look", text ("Ceiling Anticipación del limitador"), Range (0.0f, 5.0f, 0.01f), 3.0f, "ms"));
    layout.add (floatParam ("ceil_release", text ("Ceiling Recuperación del limitador"), skewed (10.0f, 500.0f, 80.0f), 80.0f, "ms"));
    layout.add (std::make_unique<Bool> (id ("ceil_os"), "Ceiling Sobremuestreo x4 (clips)", false));
    return layout;
}

ApeScapeProcessor::ApeScapeProcessor()
    : AudioProcessor (BusesProperties()
                          .withInput ("Entrada", juce::AudioChannelSet::stereo(), true)
                          .withOutput ("Salida", juce::AudioChannelSet::stereo(), true)
                          .withInput ("Sidechain", juce::AudioChannelSet::stereo(), true)),
      parameters (*this, nullptr, "apeSCape", createLayout())
{
    for (int s = 0; s < ape::numStages; ++s)
    {
        auto& h = stageHandles[(size_t) s];
        h.on = raw (stageId (s, "on"));
        h.mix = raw (stageId (s, "mix"));
        h.rate = raw (stageId (s, "rate"));
        h.position = raw (stageId (s, "pos"));
        h.shape = raw (stageId (s, "shape"));
        h.curve = raw (stageId (s, "curve"));
    }
    mode = raw ("trigger_mode");
    velocityDepth = raw ("midi_vel");
    midiHold = raw ("midi_hold");
    detAlgorithm = raw ("det_algo");
    detSource = raw ("det_source");
    detSensitivity = raw ("det_sens");
    detThreshold = raw ("det_thresh");
    detHighPass = raw ("det_hpf");
    detLowPass = raw ("det_lpf");
    detMinInterval = raw ("det_minint");
    detGroup = raw ("det_group");
    detShift = raw ("det_shift");
    detLookahead = raw ("det_look");
    detDynamic = raw ("det_dyn");

    static const char* const extraIds[numExtra] = {
        "align_delay", "align_phase", "align_invert", "align_auto", "interaction", "adapt_look",
        "spec_amount", "spec_maxcut", "spec_release", "spec_thresh", "spec_focus", "spec_smooth",
        "ring_type", "ring_amount", "ring_smooth", "ring_sens",
        "mb_on", "mb_low", "mb_high", "mb_slope", "mb_solo",
        "duck_target", "mix", "out_gain", "mono_on", "mono_hz", "mono_slope", "width",
        "ceil_mode", "ceil_level", "ceil_soft", "ceil_look", "ceil_release", "ceil_os"
    };
    for (int i = 0; i < numExtra; ++i)
        extra[(size_t) i] = raw (extraIds[i]);

    trace.enabled = juce::SystemStats::getEnvironmentVariable ("APESCAPE_TRACE", {}).isNotEmpty();
    startTimerHz (15);
}

void ApeScapeProcessor::Trace::write (const juce::String& line) const
{
    if (! enabled)
        return;
    const auto file = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("apescape_trace.txt");
    file.appendText (juce::String (juce::Time::getMillisecondCounter()) + " " + juce::String::toHexString ((juce::int64) (juce::pointer_sized_int) this)
                         + " hilo " + juce::String::toHexString ((juce::int64) (juce::pointer_sized_int) juce::Thread::getCurrentThreadId()) + " " + line + "\n");
}

void ApeScapeProcessor::traceSummary (const char* when)
{
    if (! trace.enabled)
        return;
    trace.write (juce::String (when) + ": bloques " + juce::String (trace.blocks) + ", muestras " + juce::String (trace.samples)
                     + ", pico entrada " + juce::String (trace.peakIn, 4) + ", kick " + juce::String (trace.peakKick, 4)
                     + ", salida " + juce::String (trace.peakOut, 4) + ", no finitas " + juce::String (engine.nonFiniteCount())
                     + ", solapes " + juce::String (trace.overlaps.load()));
    trace.blocks = trace.samples = 0;
    trace.peakIn = trace.peakOut = trace.peakKick = 0.0f;
}

// Ajuste automático: al pulsar Auto se pide una captura; cuando el audio la entrega, se analiza aquí (fuera del hilo
// de audio) y el resultado se escribe en Delay y en la polaridad como lo haría el usuario.
void ApeScapeProcessor::declareLatency()
{
    if (getSampleRate() <= 0.0)
        return;
    const int latency = engine.latencySamples (readParams());
    if (latency != getLatencySamples())
        setLatencySamples (latency);
}

void ApeScapeProcessor::timerCallback()
{
    declareLatency();           // el aviso al DAW sale siempre del hilo de mensajes, nunca del de audio

    auto& capture = engine.alignCapture();
    const bool pressed = extra[alignAuto]->load() > 0.5f;

    if (pressed && ! autoAlignPending)
    {
        autoAlignPending = true;
        capture.request();
    }
    else if (autoAlignPending && capture.isReady())
    {
        lastAutoAlign = ape::analyseAlignment (capture.kickData(), capture.bassData(), getSampleRate());
        capture.release();
        autoAlignPending = false;

        const auto set = [this] (const char* paramId, float value)
        {
            if (auto* param = parameters.getParameter (paramId))
            {
                param->beginChangeGesture();
                param->setValueNotifyingHost (param->convertTo0to1 (value));
                param->endChangeGesture();
            }
        };
        if (lastAutoAlign.valid)
        {
            set ("align_delay", lastAutoAlign.delayMs);
            set ("align_invert", lastAutoAlign.invert ? 1.0f : 0.0f);
        }
        set ("align_auto", 0.0f);
    }
    else if (! pressed && autoAlignPending && ! capture.isReady())
    {
        capture.release();          // se soltó antes de que llegara un kick
        autoAlignPending = false;
    }
}

bool ApeScapeProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    const auto main = layouts.getMainInputChannelSet();
    if (main != layouts.getMainOutputChannelSet())
        return false;
    if (main != juce::AudioChannelSet::mono() && main != juce::AudioChannelSet::stereo())
        return false;

    const auto sidechain = layouts.getChannelSet (true, 1);
    return sidechain.isDisabled() || sidechain == juce::AudioChannelSet::mono() || sidechain == juce::AudioChannelSet::stereo();
}

ape::EngineParams ApeScapeProcessor::readParams() const noexcept
{
    const auto get = [] (const std::atomic<float>* value) { return value->load (std::memory_order_relaxed); };

    ape::EngineParams params;
    for (int s = 0; s < ape::numStages; ++s)
    {
        const auto& h = stageHandles[(size_t) s];
        auto& stage = params.stages[(size_t) s];
        stage.on = get (h.on) > 0.5f;
        stage.mix = get (h.mix) * 0.01f;
        stage.beatsPerCycle = rateBeats ((int) get (h.rate));
        stage.position = (double) get (h.position);
        stage.shape = (int) get (h.shape);
        stage.curve = get (h.curve) * 0.01f;
    }
    params.mode = (ape::TriggerMode) (int) get (mode);
    params.velocityDepth = get (velocityDepth) * 0.01f;
    params.midiHold = get (midiHold) > 0.5f;
    params.detector.algorithm = (ape::DetectorAlgorithm) (int) get (detAlgorithm);
    params.detector.sensitivity = get (detSensitivity) * 0.01f;
    params.detector.thresholdDb = get (detThreshold);
    params.detector.highPassHz = get (detHighPass) <= 10.0f ? 0.0f : get (detHighPass);
    params.detector.lowPassHz = get (detLowPass);
    params.detector.minIntervalMs = get (detMinInterval);
    params.detector.groupMs = get (detGroup);
    params.detectFromMain = get (detSource) > 0.5f;
    params.shiftMs = get (detShift);
    params.lookaheadMs = get (detLookahead);
    params.dynamicDepth = get (detDynamic) * 0.01f;

    params.alignDelayMs = get (extra[alignDelay]);
    params.phaseDegrees = get (extra[alignPhase]);
    params.invert = get (extra[alignInvert]) > 0.5f;
    params.interaction = (ape::Interaction) (int) get (extra[interaction]);
    params.adaptiveLookaheadMs = get (extra[adaptLook]);
    params.spectra.amount = get (extra[specAmount]) * 0.01f;
    params.spectra.maxCutDb = get (extra[specMaxCut]);
    params.spectra.releaseMs = get (extra[specRelease]);
    params.spectra.thresholdDb = get (extra[specThreshold]);
    params.spectra.focusHz = get (extra[specFocus]);
    params.spectra.smooth = get (extra[specSmooth]) * 0.01f;
    params.ringMod.type = (ape::RingModType) (int) get (extra[ringType]);
    params.ringMod.amount = get (extra[ringAmount]) * 0.01f;
    params.ringMod.smooth = get (extra[ringSmooth]) * 0.01f;
    params.ringMod.sensitivity = get (extra[ringSens]) * 0.01f;
    params.multiband = get (extra[mbOn]) > 0.5f;
    params.crossoverLowHz = get (extra[mbLow]);
    params.crossoverHighHz = get (extra[mbHigh]);
    params.slope = (ape::CrossoverSlope) (int) get (extra[mbSlope]);
    params.soloBand = (int) get (extra[mbSolo]);

    params.duckTarget = (ape::DuckTarget) (int) get (extra[duckTarget]);
    params.mix = get (extra[mix]) * 0.01f;
    params.outputGainDb = get (extra[outGain]);
    params.stereo.monoMaker = get (extra[monoOn]) > 0.5f;
    params.stereo.monoHz = get (extra[monoHz]);
    params.stereo.monoSlope = (int) get (extra[monoSlope]);
    params.stereo.width = get (extra[width]) * 0.01f;
    params.ceiling.mode = (ape::CeilingMode) (int) get (extra[ceilMode]);
    params.ceiling.ceilingDb = get (extra[ceilLevel]);
    params.ceiling.softness = get (extra[ceilSoft]) * 0.01f;
    params.ceiling.lookaheadMs = get (extra[ceilLook]);
    params.ceiling.releaseMs = get (extra[ceilRelease]);
    params.ceiling.oversample = get (extra[ceilOversample]) > 0.5f;
    return params;
}

void ApeScapeProcessor::prepareToPlay (double sampleRate, int samplesPerBlock)
{
    traceSummary ("prepare (lo anterior)");
    trace.preparing = true;
    if (trace.processing.load())
        ++trace.overlaps;
    trace.write ("prepare " + juce::String (sampleRate, 0) + " Hz, bloque " + juce::String (samplesPerBlock)
                     + (trace.processing.load() ? "  *** CON EL AUDIO PROCESANDO ***" : ""));
    const struct Done { Trace& t; ~Done() { t.preparing = false; } } done { trace };
    engine.prepare (sampleRate, samplesPerBlock);
    kickHistory.assign ((size_t) (0.25 * sampleRate) + (size_t) samplesPerBlock + 16, 0.0f);     // cubre la latencia máxima más un bloque
    kickWrite = 0;
    for (auto& history : bypassHistory)
        history.assign ((size_t) (0.25 * sampleRate) + 16, 0.0f);
    bypassWrite = 0;
    for (int s = 0; s < ape::numStages; ++s)
        engine.setCustomShape (s, customShapes[(size_t) s]);
    reportedLatency = engine.latencySamples (readParams());
    setLatencySamples (reportedLatency);
}

void ApeScapeProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi)
{
    juce::ScopedNoDenormals noDenormals;
    const auto params = readParams();

    if (trace.enabled)
    {
        if (trace.processing.exchange (true))
        {
            ++trace.overlaps;
            trace.write ("*** DOS HILOS EN processBlock A LA VEZ ***");
        }
        const auto thread = (juce::int64) (juce::pointer_sized_int) juce::Thread::getCurrentThreadId();
        double bpmNow = -1.0;
        bool playingNow = false;
        if (auto* head = getPlayHead())
            if (const auto position = head->getPosition())
            {
                bpmNow = position->getBpm().orFallback (-2.0);
                playingNow = position->getIsPlaying();
            }
        if (thread != trace.lastThread || bpmNow != trace.lastBpm || playingNow != trace.lastPlaying || buffer.getNumSamples() != trace.lastSize)
        {
            if (trace.changes++ < 400)
                trace.write ("cambio: hilo, bpm " + juce::String (bpmNow, 3) + ", sonando " + juce::String ((int) playingNow)
                                 + ", bloque de " + juce::String (buffer.getNumSamples()) + ", en el bloque " + juce::String (trace.blocks));
            trace.lastThread = thread;
            trace.lastBpm = bpmNow;
            trace.lastPlaying = playingNow;
            trace.lastSize = buffer.getNumSamples();
        }
        if (trace.preparing.load())
        {
            ++trace.overlaps;
            trace.write ("*** processBlock DURANTE prepare ***");
        }
        if (trace.blocks < 2)
            trace.write ("bloque " + juce::String (trace.blocks) + ": " + juce::String (buffer.getNumSamples()) + " muestras, " + juce::String (buffer.getNumChannels())
                             + " canales, modo " + juce::String ((int) params.mode) + ", interaccion " + juce::String ((int) params.interaction)
                             + ", latencia declarada " + juce::String (getLatencySamples()) + ", del motor " + juce::String (engine.latencySamples (params))
                             + ", frecuencia " + juce::String (getSampleRate(), 0));
        ++trace.blocks;
        trace.samples += buffer.getNumSamples();
        const auto mainIn = getBusBuffer (buffer, true, 0);
        trace.peakIn = std::max (trace.peakIn, mainIn.getMagnitude (0, buffer.getNumSamples()));
        if (getBusCount (true) > 1 && getBus (true, 1)->isEnabled())
            trace.peakKick = std::max (trace.peakKick, getBusBuffer (buffer, true, 1).getMagnitude (0, buffer.getNumSamples()));
    }
    const struct Done { Trace& t; juce::AudioBuffer<float>& b; ApeScapeProcessor& p; ~Done()
    {
        if (! t.enabled)
            return;
        t.peakOut = std::max (t.peakOut, p.getBusBuffer (b, false, 0).getMagnitude (0, b.getNumSamples()));
        if (t.preparing.load())
            ++t.overlaps;
        t.processing = false;
    } } done { trace, buffer, *this };

    int numNotes = 0;
    for (const auto metadata : midi)
    {
        const auto message = metadata.getMessage();
        if ((message.isNoteOn() || message.isNoteOff()) && numNotes < maxNotesPerBlock)
            noteEvents[(size_t) numNotes++] = { metadata.samplePosition, message.isNoteOn(), message.getFloatVelocity() };
    }
    midi.clear();

    ape::TransportInfo transport;
    if (auto* head = getPlayHead())
        if (const auto position = head->getPosition())
        {
            // Algunos DAW dan tempo 0 o sin sentido (parados, o al empezar un render): se conserva el último válido.
            if (const auto bpm = position->getBpm())
                if (std::isfinite (*bpm) && *bpm >= 1.0 && *bpm <= 2000.0)
                    lastBpm = *bpm;
            if (const auto ppq = position->getPpqPosition())
            {
                transport.ppq = *ppq;
                transport.hasPpq = true;
            }
            transport.playing = position->getIsPlaying();
        }
    transport.bpm = lastBpm;

    auto mainBus = getBusBuffer (buffer, true, 0);
    float* channels[ape::maxChannels] = {};
    const int numChannels = juce::jmin (mainBus.getNumChannels(), ape::maxChannels);
    for (int c = 0; c < numChannels; ++c)
        channels[c] = mainBus.getWritePointer (c);

    const float* sidechain[ape::maxChannels] = {};
    int numSidechain = 0;
    if (getBusCount (true) > 1 && getBus (true, 1)->isEnabled())
    {
        auto sidechainBus = getBusBuffer (buffer, true, 1);
        numSidechain = juce::jmin (sidechainBus.getNumChannels(), ape::maxChannels);
        for (int c = 0; c < numSidechain; ++c)
            sidechain[c] = sidechainBus.getReadPointer (c);
    }

    feedBypass (mainBus, false);

    // Scope: picos de kick y de entrada antes de procesar, y de salida después, colocados por posición musical.
    const int numSamples = buffer.getNumSamples();
    const double ppqPerSample = transport.bpm / (60.0 * getSampleRate());
    const double startPpq = transport.playing && transport.hasPpq ? transport.ppq : freePpq;
    for (int i = 0; i < numSamples; ++i)
    {
        const double ppq = startPpq + ppqPerSample * i;
        float kick = 0.0f, in = 0.0f;
        for (int c = 0; c < numSidechain; ++c)
            kick = std::max (kick, std::abs (sidechain[c][i]));
        for (int c = 0; c < numChannels; ++c)
            in = std::max (in, std::abs (channels[c][i]));
        ScopeData::write (scope.kick, scopeColumn[0], ppq, kick);
        ScopeData::write (scope.input, scopeColumn[1], ppq, in);

        // El kick se guarda para sumarlo después a la salida, que llega con `reportedLatency` muestras de retraso.
        float kickMono = 0.0f;
        for (int c = 0; c < numSidechain; ++c)
            kickMono += sidechain[c][i];
        kickHistory[(size_t) ((kickWrite + i) % (int) kickHistory.size())] = numSidechain > 0 ? kickMono / (float) numSidechain : 0.0f;
    }

    engine.process (channels, numChannels, sidechain, numSidechain, numSamples, transport, params, noteEvents.data(), numNotes);

    const double latencyPpq = ppqPerSample * reportedLatency;        // la salida corresponde a un momento anterior
    for (int i = 0; i < numSamples; ++i)
    {
        float out = 0.0f, mono = 0.0f;
        for (int c = 0; c < numChannels; ++c)
        {
            out = std::max (out, std::abs (channels[c][i]));
            mono += channels[c][i];
        }
        mono /= (float) std::max (1, numChannels);
        const int size = (int) kickHistory.size();
        const float alignedKick = kickHistory[(size_t) (((kickWrite + i - reportedLatency) % size + size) % size)];
        ScopeData::write (scope.output, scopeColumn[2], startPpq + ppqPerSample * i - latencyPpq, out);
        ScopeData::write (scope.sum, scopeColumn[3], startPpq + ppqPerSample * i - latencyPpq, alignedKick + mono);

        const int w = (waveWrite + i) % ScopeData::waveSize;
        scope.wave[(size_t) w].store (mono, std::memory_order_relaxed);
    }
    kickWrite = (kickWrite + numSamples) % (int) kickHistory.size();
    waveWrite = (waveWrite + numSamples) % ScopeData::waveSize;
    scope.waveIndex.store (waveWrite, std::memory_order_relaxed);
    freePpq = startPpq + ppqPerSample * numSamples;
    scope.playPosition.store (freePpq, std::memory_order_relaxed);
    scope.bpm.store (transport.bpm, std::memory_order_relaxed);

    // El audio solo anota la latencia que usa; declararla al DAW es cosa del temporizador (hilo de mensajes).
    reportedLatency = engine.latencySamples (params);
}

void ApeScapeProcessor::feedBypass (juce::AudioBuffer<float>& mainBus, bool replaceWithDelayed) noexcept
{
    const int numSamples = mainBus.getNumSamples();
    const int numChannels = juce::jmin (mainBus.getNumChannels(), ape::maxChannels);
    const int size = (int) bypassHistory[0].size();
    if (size < 2)
        return;
    const int delay = juce::jlimit (0, size - 1, reportedLatency);

    for (int c = 0; c < numChannels; ++c)
    {
        auto* data = mainBus.getWritePointer (c);
        auto& history = bypassHistory[(size_t) c];
        int write = bypassWrite;
        for (int i = 0; i < numSamples; ++i)
        {
            history[(size_t) write] = data[i];
            if (replaceWithDelayed)
            {
                int read = write - delay;
                data[i] = history[(size_t) (read < 0 ? read + size : read)];
            }
            if (++write == size)
                write = 0;
        }
    }
    bypassWrite = (bypassWrite + numSamples) % size;
}

// Bypass del DAW: la entrada sale tal cual, pero con el mismo retraso que declara el plugin.
void ApeScapeProcessor::processBlockBypassed (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi)
{
    midi.clear();
    reportedLatency = engine.latencySamples (readParams());     // puede arrancar ya en bypass, sin haber procesado nunca
    auto mainBus = getBusBuffer (buffer, true, 0);
    feedBypass (mainBus, true);
    for (int c = getMainBusNumInputChannels(); c < getTotalNumOutputChannels(); ++c)
        buffer.clear (c, 0, buffer.getNumSamples());
}

juce::AudioProcessorEditor* ApeScapeProcessor::createEditor()
{
    return new ApeScapeEditor (*this);
}

// --- Formas personalizadas y estado

void ApeScapeProcessor::setCustomShape (int stage, const ape::Shape& shape)
{
    customShapes[(size_t) stage] = shape;
    engine.setCustomShape (stage, shape);
}

juce::String ApeScapeProcessor::shapeToString (const ape::Shape& shape)
{
    juce::StringArray parts;
    for (const auto& point : shape.getPoints())
        parts.add (juce::String (point.x, 6) + "," + juce::String (point.y, 6) + "," + juce::String (point.curve, 6));
    return parts.joinIntoString (";");
}

ape::Shape ApeScapeProcessor::shapeFromString (const juce::String& source)
{
    std::vector<ape::ShapePoint> points;
    for (const auto& part : juce::StringArray::fromTokens (source, ";", ""))
    {
        const auto fields = juce::StringArray::fromTokens (part, ",", "");
        if (fields.size() == 3)
            points.push_back ({ fields[0].getFloatValue(), fields[1].getFloatValue(), fields[2].getFloatValue() });
    }
    return points.size() >= 2 ? ape::Shape (std::move (points)) : ape::Shape();
}

juce::ValueTree ApeScapeProcessor::buildState()
{
    auto state = parameters.copyState();
    state.setProperty ("stateVersion", 1, nullptr);
    for (int s = 0; s < ape::numStages; ++s)
        state.setProperty ("customShape" + juce::String (s + 1), shapeToString (customShapes[(size_t) s]), nullptr);
    state.setProperty ("presetName", presetName, nullptr);
    return state;
}

void ApeScapeProcessor::applyState (const juce::ValueTree& state)
{
    for (int s = 0; s < ape::numStages; ++s)
        setCustomShape (s, shapeFromString (state.getProperty ("customShape" + juce::String (s + 1)).toString()));
    presetName = state.getProperty ("presetName").toString();
    auto copy = state.createCopy();
    if (auto autoParam = copy.getChildWithProperty ("id", "align_auto"); autoParam.isValid())
        autoParam.setProperty ("value", 0.0f, nullptr);             // Auto es una pulsación: nunca se carga encendido
    parameters.replaceState (copy);
    if (juce::MessageManager::existsAndIsCurrentThread())
        declareLatency();
    if (onStateReplaced)
        onStateReplaced();
}

juce::String ApeScapeProcessor::getStateAsXml()
{
    const auto xml = buildState().createXml();
    return xml != nullptr ? xml->toString() : juce::String();
}

bool ApeScapeProcessor::setStateFromXml (const juce::String& text)
{
    const auto xml = juce::parseXML (text);
    if (xml == nullptr || ! xml->hasTagName (parameters.state.getType()))
        return false;
    applyState (juce::ValueTree::fromXml (*xml));
    return true;
}

void ApeScapeProcessor::resetToDefaults()
{
    for (auto* param : getParameters())
        param->setValueNotifyingHost (param->getDefaultValue());
    for (int s = 0; s < ape::numStages; ++s)
        setCustomShape (s, ape::Shape());
    presetName = {};
    if (onStateReplaced)
        onStateReplaced();
}

bool ApeScapeProcessor::loadFactoryPreset (int index)
{
    const auto& all = factoryPresets();
    if (index < 0 || index >= (int) all.size())
        return false;
    const auto& preset = all[(size_t) index];

    for (auto* param : getParameters())
        if (auto* ranged = dynamic_cast<juce::RangedAudioParameter*> (param))
        {
            float target = ranged->getDefaultValue();
            for (const auto& [id, value] : preset.values)
                if (ranged->paramID == id)
                    target = ranged->convertTo0to1 (value);
            if (std::abs (ranged->getValue() - target) > 1.0e-7f)
                ranged->setValueNotifyingHost (target);
        }

    for (int s = 0; s < ape::numStages; ++s)
    {
        ape::Shape shape;
        for (const auto& [stage, points] : preset.shapes)
            if (stage == s)
                shape = shapeFromString (points);
        setCustomShape (s, shape);
    }
    presetName = text (preset.name);
    if (juce::MessageManager::existsAndIsCurrentThread())
        declareLatency();
    updateHostDisplay (juce::AudioProcessor::ChangeDetails().withNonParameterStateChanged (true));
    if (onStateReplaced)
        onStateReplaced();
    return true;
}

void ApeScapeProcessor::switchAb (int slot)
{
    if (slot == abSlot)
        return;
    abStates[abSlot] = getStateAsXml();
    abSlot = slot;
    if (abStates[slot].isNotEmpty())
        setStateFromXml (abStates[slot]);
}

void ApeScapeProcessor::copyAbToOther()
{
    abStates[1 - abSlot] = getStateAsXml();
}

void ApeScapeProcessor::getStateInformation (juce::MemoryBlock& destData)
{
    auto state = buildState();
    state.setProperty ("uiWidth", uiWidth, nullptr);
    state.setProperty ("selectedStage", selectedStage, nullptr);
    state.setProperty ("scopeView", scopeView, nullptr);
    state.setProperty ("tourShown", tourShown.load(), nullptr);
    if (const auto xml = state.createXml())
        copyXmlToBinary (*xml, destData);
}

void ApeScapeProcessor::setStateInformation (const void* data, int sizeInBytes)
{
    const auto xml = getXmlFromBinary (data, sizeInBytes);
    if (xml == nullptr || ! xml->hasTagName (parameters.state.getType()))
        return;

    const auto state = juce::ValueTree::fromXml (*xml);
    uiWidth = state.getProperty ("uiWidth", 0);
    selectedStage = juce::jlimit (0, ape::numStages - 1, (int) state.getProperty ("selectedStage", 0));
    scopeView = state.getProperty ("scopeView", false);
    tourShown = (bool) state.getProperty ("tourShown", true);     // sin la propiedad: proyecto de antes de la ayuda
    applyState (state);
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new ApeScapeProcessor();
}
