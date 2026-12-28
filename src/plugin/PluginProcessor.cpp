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
    // Añadido después (2026-12-21): al final, para no mover el orden de los que ya había.
    layout.add (std::make_unique<Bool> (id ("adapt_lock"), "Adaptive Phase lock", false));
    // Añadido el 2026-12-28, también al final: los proyectos de antes no lo tienen y se abren con él apagado.
    layout.add (std::make_unique<Bool> (id ("midi_live"), "MIDI Kick de Live", false));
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
    kickLive = raw ("midi_live");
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
        "ceil_mode", "ceil_level", "ceil_soft", "ceil_look", "ceil_release", "ceil_os",
        "adapt_lock"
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
    autoAlignTick();
    learnTick();
    sectionsTick();
}

// --- Cantidad por sección ---------------------------------------------------------------------------------------------
void ApeScapeProcessor::sectionsTick()
{
    const juce::ScopedLock guard (sectionsLock);
    if (! sections.on && ! sectionsView && ! sections.hasAmounts())
        return;
    const bool playing = hostPlaying.load (std::memory_order_relaxed);
    sections.update (link->info(), link->alive(), songPosition.load (std::memory_order_relaxed), playing, ! playing && ! isNonRealtime(),
                     juce::Time::getMillisecondCounterHiRes());
    publishSections();
}

void ApeScapeProcessor::publishSections()
{
    ape::SectionTable table;
    sections.fill (table);
    if (table == sectionTable)          // solo la escribe quien tiene sectionsLock: leerla aquí es seguro
        return;
    const juce::SpinLock::ScopedLockType guard (sectionTableLock);
    sectionTable = table;
    sectionTableVersion.fetch_add (1, std::memory_order_release);
}

ApeScapeProcessor::SectionsReport ApeScapeProcessor::getSections()
{
    const juce::ScopedLock guard (sectionsLock);
    return { sections.on, sections.getState(), sections.rows() };
}

void ApeScapeProcessor::setSectionsOn (bool shouldBeOn)
{
    {
        const juce::ScopedLock guard (sectionsLock);
        if (sections.on == shouldBeOn)
            return;
        sections.on = shouldBeOn;
        publishSections();
    }
    sectionsEdited();
}

void ApeScapeProcessor::setSectionAmount (const SectionId& id, float amount, bool finished)
{
    {
        const juce::ScopedLock guard (sectionsLock);
        sections.setAmount (id, amount);
        publishSections();
    }
    if (finished)
        sectionsEdited();
}

void ApeScapeProcessor::resetSectionAmounts()
{
    {
        const juce::ScopedLock guard (sectionsLock);
        sections.resetAmounts();
        publishSections();
    }
    sectionsEdited();
}

void ApeScapeProcessor::sectionsEdited()
{
    updateHostDisplay (juce::AudioProcessor::ChangeDetails().withNonParameterStateChanged (true));
}

// --- Aprender ---------------------------------------------------------------------------------------------------------
void ApeScapeProcessor::startLearning (int bars)
{
    bars = juce::jlimit (1, 16, bars);
    if (extra[interaction]->load() != 1.0f)
    {
        learnMessage = text ("Aprender: activa Adaptive");
        learnDetail = text ("Aprender forma parte de Adaptive: elige Adaptive en Interacción y vuelve a pulsar.");
        return;
    }
    const int numerator = juce::jmax (1, timeSigNumerator.load()), denominator = juce::jmax (1, timeSigDenominator.load());
    const double beats = bars * numerator * 4.0 / denominator;
    engine.requestLearn (beats, bars);
    learning = true;
    learnMessage = text ("Aprender: dale al play…");
    learnDetail = text ("Empieza a grabar en cuanto suena el proyecto. Graba ") + juce::String (bars) + text (" compases de ") + juce::String (numerator)
                  + "/" + juce::String (denominator) + text (" sin saltos: si el bucle del DAW es más corto, se para.");
}

void ApeScapeProcessor::cancelLearning()
{
    engine.cancelLearn();
    learning = false;
    learnMessage = text ("Aprender: cancelado");
    learnDetail = {};
}

void ApeScapeProcessor::forgetLearned()
{
    cancelLearning();
    *learned = {};
    engine.setLearnedTable (*learned);
    engine.resetLearnedCounters();
    learnMessage = text ("Sin aprender");
    learnDetail = {};
    updateHostDisplay (juce::AudioProcessor::ChangeDetails().withNonParameterStateChanged (true));
}

void ApeScapeProcessor::learnTick()
{
    if (! learning)
        return;
    using S = ape::LearnState;
    const auto state = engine.learnStatus();
    if (state == S::waiting || state == S::recording)
    {
        learnMessage = state == S::waiting ? text ("Aprender: dale al play…")
                                           : text ("Aprendiendo… ") + juce::String (juce::roundToInt (100.0f * engine.learnFraction())) + " %";
        return;
    }
    learning = false;
    if (state == S::ready)
    {
        auto table = std::make_unique<ape::LearnedTable>();
        if (engine.buildLearnedTable (*table))
        {
            *learned = *table;
            engine.setLearnedTable (*learned);
            engine.resetLearnedCounters();
            learnMessage = text ("Aprendido: ") + juce::String (table->bars) + text (" compases, ") + juce::String (table->count) + " golpes";
            learnDetail = text ("Adaptive usa lo aprendido en cada golpe que reconoce (misma posición y misma nota que al aprender) y decide como "
                              "siempre en los demás. Se guarda con el proyecto. Si cambias el bajo, el tempo o la anticipación, vuelve a aprender.");
            updateHostDisplay (juce::AudioProcessor::ChangeDetails().withNonParameterStateChanged (true));
        }
        else
        {
            learnMessage = text ("Aprender: no hubo golpes");
            learnDetail = text ("En lo grabado no sonaron a la vez kick y bajo. Comprueba el sidechain y que el bajo suene con el kick.");
        }
        return;
    }
    const auto why = state == S::failedStopped ? text ("se paró el transporte")
                   : state == S::failedJump    ? text ("el DAW saltó (¿bucle más corto?)")
                   : state == S::failedTooLong ? text ("demasiado largo")
                   : state == S::failedOff     ? text ("se apagó Adaptive")
                                               : text ("cancelado");
    learnMessage = text ("Aprender: ") + why;
    learnDetail = text ("No se ha cambiado lo aprendido antes. Pon el proyecto a sonar desde un compás y deja que pasen los compases pedidos sin parar ni saltar.");
    engine.cancelLearn();
}

ApeScapeProcessor::LearnReport ApeScapeProcessor::getLearnReport() const
{
    LearnReport r;
    r.running = learning;
    r.progress = engine.learnFraction();
    r.hasTable = learned->count > 0;
    r.bars = learned->bars;
    r.hits = learned->count;
    r.used = engine.learnedUses();
    r.missed = engine.learnedMisses();
    r.usability = engine.learnedUsability();
    r.summary = learnMessage.isNotEmpty() ? learnMessage
              : r.hasTable ? text ("Aprendido: ") + juce::String (r.bars) + text (" compases, ") + juce::String (r.hits) + " golpes"
                           : text ("Sin aprender");
    r.detail = learnDetail;
    if (r.hasTable && ! r.running)
    {
        if (r.usability == 2)
            r.summary = text ("Aprendido con otra anticipación: vuelve a aprender");
        else if (r.usability == 3)
            r.summary = text ("Aprendido con otro tempo: vuelve a aprender");
        else if (r.used + r.missed > 0)
            r.summary = text ("Aprendido: ") + juce::String (r.bars) + text (" c. · reconoce ") + juce::String (r.used) + " de " + juce::String (r.used + r.missed);
    }
    return r;
}

juce::String ApeScapeProcessor::learnedToString (const ape::LearnedTable& table)
{
    juce::String text;
    text << table.bars << ";" << juce::String (table.loopBeats, 6) << ";" << juce::String (table.windowMs, 4) << ";" << juce::String (table.bpm, 4);
    for (int h = 0; h < table.count; ++h)
    {
        const auto& hit = table.hits[(size_t) h];
        text << ";" << juce::String (hit.position, 6) << "," << juce::String (hit.wRe, 6) << "," << juce::String (hit.wIm, 6) << ","
             << juce::String (hit.turn, 6) << "," << juce::String (hit.seen, 6) << "," << (hit.hasTurn ? 1 : 0) << ","
             << juce::String (hit.spread, 6) << "," << (hit.live ? 1 : 0);
    }
    return text;
}

bool ApeScapeProcessor::learnedFromString (const juce::String& text, ape::LearnedTable& table)
{
    table = {};
    const auto parts = juce::StringArray::fromTokens (text, ";", "");
    if (parts.size() < 5)
        return false;
    table.bars = parts[0].getIntValue();
    table.loopBeats = parts[1].getDoubleValue();
    table.windowMs = parts[2].getFloatValue();
    table.bpm = parts[3].getFloatValue();
    if (table.loopBeats <= 0.0 || table.bpm <= 0.0f)
        return false;
    for (int p = 4; p < parts.size() && table.count < ape::LearnedTable::maxHits; ++p)
    {
        const auto fields = juce::StringArray::fromTokens (parts[p], ",", "");
        if (fields.size() != 8)
            continue;
        auto& hit = table.hits[(size_t) table.count++];
        hit.position = fields[0].getDoubleValue();
        hit.wRe = fields[1].getFloatValue();
        hit.wIm = fields[2].getFloatValue();
        hit.turn = fields[3].getFloatValue();
        hit.seen = fields[4].getFloatValue();
        hit.hasTurn = fields[5].getIntValue() != 0;
        hit.spread = fields[6].getFloatValue();
        hit.live = fields[7].getIntValue() != 0;
    }
    return table.count > 0;
}

void ApeScapeProcessor::setParameterFromUi (const char* paramId, float value)
{
    if (auto* param = parameters.getParameter (paramId))
    {
        param->beginChangeGesture();
        param->setValueNotifyingHost (param->convertTo0to1 (value));
        param->endChangeGesture();
    }
}

// Auto, paso a paso (15 veces por segundo, en el hilo de mensajes):
//  1. Pulsado: se graban hasta 4 golpes a la vez a la entrada (kick y bajo sin procesar) y a la salida de la
//     alineación actual (el «antes»).
//  2. Con los golpes: análisis (PhaseAnalysis.h). Si no hay base fiable, se dice por qué y no se toca nada.
//  3. Se aplican Delay y polaridad (y Fase a 0: el análisis supone el bajo sin girar). El Delay se desliza.
//  4. Cuando ha terminado de deslizar, se graban 2 golpes más a la salida y se mide el «después». Si no ha
//     mejorado de verdad, se vuelve a lo que había.
void ApeScapeProcessor::autoAlignTick()
{
    auto& heard = engine.heardAlignCapture();
    const bool pressed = extra[alignAuto]->load() > 0.5f;
    const double now = juce::Time::getMillisecondCounterHiRes();

    if (autoStage == AutoStage::idle)
    {
        if (! pressed)
            return;
        if (getSampleRate() <= 0.0)
        {
            autoReport = {};
            finishAutoAlign (ape::AlignStatus::noKick);        // sin preparar no llega audio: no se queda pulsado
            return;
        }
        heard.request (ape::AlignCapture::maxHits, 0.0, 4.0);
        autoStage = AutoStage::capturing;
        autoStageStartedMs = now;
        autoLastAudioCount = audioSamplesProcessed.load (std::memory_order_relaxed);
        autoLastAudioMs = now;
        autoReport = {};
        autoReport.running = true;
        autoReport.summary = juce::String::fromUTF8 ("Auto: esperando el kick…");
        autoReport.detail = juce::String::fromUTF8 ("Escucha hasta 8 golpes de kick con el bajo que suena con ellos (unos dos compases), propone el Delay y la polaridad, "
                                                    "los aplica y lo comprueba con 4 golpes más. Necesita el proyecto sonando y el kick en el sidechain.");
        return;
    }

    if (! pressed)
    {
        // Se soltó Auto a mitad. Si ya se había aplicado, se queda (sin comprobar).
        finishAutoAlign (autoStage == AutoStage::verifying ? ape::AlignStatus::notVerified : ape::AlignStatus::cancelled);
        return;
    }

    if (autoStage == AutoStage::capturing)
    {
        if (! heard.isReady())
        {
            autoReport.summary = juce::String::fromUTF8 ("Auto: escuchando… ") + juce::String (heard.hitCount()) + "/" + juce::String (ape::AlignCapture::maxHits);
            if (audioStalled (now))                             // el proyecto no suena: no va a llegar ningún kick
                finishAutoAlign (ape::AlignStatus::noKick);
            return;
        }

        // Lo que suena ahora, con todo lo que haya puesto: la corrección es un cambio sobre ello.
        autoReport.estimate = ape::estimateAlignment (heard, extra[alignDelay]->load(), extra[alignInvert]->load() > 0.5f);
        heard.release();
        const auto& e = autoReport.estimate;
        autoReport.before = (float) (e.broadbandDecides() ? e.measuredBeforeBroad : e.measuredBefore);
        if (e.status != ape::AlignStatus::ok)
        {
            finishAutoAlign (e.status);
            return;
        }

        autoPreviousDelay = extra[alignDelay]->load();
        autoPreviousInvert = extra[alignInvert]->load() > 0.5f;
        autoPreviousPhase = extra[alignPhase]->load();
        setParameterFromUi ("align_delay", (float) e.delayMs);
        setParameterFromUi ("align_invert", e.invert ? 1.0f : 0.0f);

        // Espera a que el Delay termine de deslizar (velocidad máxima de GlidingDelay) antes de volver a medir.
        const double glideSeconds = std::abs (e.delayMs - autoPreviousDelay) * 0.001 / ape::GlidingDelay::maxSpeed;
        heard.request (4, 0.15 + glideSeconds, 4.0);
        autoStage = AutoStage::verifying;
        autoStageStartedMs = now;
        autoReport.summary = juce::String::fromUTF8 ("Auto: comprobando…");
        return;
    }

    if (autoStage == AutoStage::verifying)
    {
        if (! heard.isReady())
        {
            autoReport.summary = juce::String::fromUTF8 ("Auto: comprobando… ") + juce::String (heard.hitCount()) + "/4";
            if (audioStalled (now))
                finishAutoAlign (ape::AlignStatus::notVerified);
            return;
        }
        // Se comprueba con la misma medida que decidió: banda ancha si kick y bajo son la misma señal, graves si no.
        const bool broadband = autoReport.estimate.broadbandDecides();
        double after = 0.0;
        const bool measured = heard.hitCount() > 0
                              && ape::measureCoherence (heard, after, broadband ? ape::analysis::Band::broad : ape::analysis::Band::low);
        heard.release();
        if (! measured)
        {
            finishAutoAlign (ape::AlignStatus::notVerified);
            return;
        }
        autoReport.after = (float) after;
        autoReport.measuredAfter = true;
        // Se queda solo si mejora de verdad y, en graves, si kick y bajo acaban sumando (no basta con cancelarse menos).
        if (after < autoReport.before + (broadband ? 0.5 * ape::analysis::minImprovementBroad : 0.02)
            || (! broadband && after < ape::analysis::minVerified))
        {
            setParameterFromUi ("align_delay", autoPreviousDelay);
            setParameterFromUi ("align_invert", autoPreviousInvert ? 1.0f : 0.0f);
            setParameterFromUi ("align_phase", autoPreviousPhase);
            finishAutoAlign (ape::AlignStatus::notImproved);
            return;
        }
        finishAutoAlign (ape::AlignStatus::ok);
    }
}

// Mientras llega audio, los plazos los pone la captura en tiempo de audio (4 s sin un kick). Esto solo cubre que el
// audio deje de llegar (transporte parado, DAW sin reproducir): 3 s de reloj sin una sola muestra nueva.
bool ApeScapeProcessor::audioStalled (double now)
{
    const auto processed = audioSamplesProcessed.load (std::memory_order_relaxed);
    if (processed != autoLastAudioCount)
    {
        autoLastAudioCount = processed;
        autoLastAudioMs = now;
        return false;
    }
    return now - autoLastAudioMs > 3000.0;
}

void ApeScapeProcessor::finishAutoAlign (ape::AlignStatus status)
{
    engine.heardAlignCapture().release();
    const bool wasVerifying = autoStage == AutoStage::verifying;
    autoStage = AutoStage::idle;
    if (extra[alignAuto]->load() > 0.5f)
        setParameterFromUi ("align_auto", 0.0f);

    auto& r = autoReport;
    const auto& e = r.estimate;
    r.running = false;
    r.status = status;
    r.applied = status == ape::AlignStatus::ok || (status == ape::AlignStatus::notVerified && wasVerifying);
    r.delayMs = extra[alignDelay]->load();
    r.invert = extra[alignInvert]->load() > 0.5f;

    const auto u8 = [] (const char* text) { return juce::String::fromUTF8 (text); };
    const auto num = [] (double v, int decimals) { return juce::String (v, decimals).replaceCharacter ('.', ','); };
    const auto setting = [&] { return num (r.delayMs, 2) + " ms" + (r.invert ? u8 (" · invertido") : juce::String()); };
    const juce::String late = e.bassLate ? u8 ("El bajo llega ") + num (-e.lagMs, 1) + u8 (" ms tarde y no se puede adelantar sin latencia: "
                                                                                          "la corrección solo mejora la suma en graves. ")
                                         : juce::String();
    const juce::String how = e.timeDefined && ! e.bassLate
        ? u8 ("Kick y bajo comparten forma de onda: se ha corregido el retardo medido (") + num (e.lagMs, 2) + u8 (" ms) y la polaridad por separado. ")
        : u8 ("Kick y bajo son sonidos distintos: no hay un retardo único entre ellos, así que se ha buscado la mejor suma en graves "
              "mientras suena el kick (fase en graves sin corregir: ") + num (e.lowPhaseDegrees, 0) + u8 ("°), con el menor retardo posible. ");

    switch (status)
    {
        case ape::AlignStatus::ok:
            r.summary = u8 ("Auto: ") + setting() + u8 ("\ncoherencia ") + num (r.before, 3) + u8 (" → ") + num (r.after, 3);
            r.detail = late + how + (e.adaptiveWouldHelp && extra[interaction]->load() != 1.0f
                                         ? u8 ("La fase cambia algo de un golpe a otro: Adaptive (en Interacción) puede corregir cada golpe por separado. ")
                                         : juce::String())
                       + u8 ("Medido en ") + juce::String (e.hits) + u8 (" golpes y comprobado después: la coherencia ")
                       + (e.broadbandDecides() ? u8 ("(banda ancha) ") : u8 ("en graves ")) + u8 ("pasa de ")
                       + num (r.before, 3) + u8 (" a ") + num (r.after, 3) + ".";
            break;
        case ape::AlignStatus::notImproved:
            r.summary = u8 ("Auto: no mejoraba;\nse ha deshecho");
            r.detail = u8 ("Se aplicó ") + num (e.delayMs, 2) + " ms" + (e.invert ? u8 (" e invertido") : juce::String())
                       + u8 (", pero al volver a medir la coherencia pasaba de ") + num (r.before, 2) + u8 (" a ") + num (r.after, 2)
                       + u8 (": no es una mejora fiable y se ha vuelto a lo que había.");
            break;
        case ape::AlignStatus::notVerified:
            r.summary = u8 ("Auto: ") + setting() + u8 ("\n(sin comprobar)");
            r.detail = how + u8 ("Se aplicó, pero no llegó otro kick para comprobarlo.");
            break;
        case ape::AlignStatus::alreadyAligned:
            r.summary = u8 ("Auto: ya suman bien\n(coherencia ") + num (r.before, 3) + ")";
            r.detail = late + u8 ("Lo mejor posible daría ") + num (e.broadbandDecides() ? e.predictedBroad : e.predicted, 3) + u8 (" y ahora hay ") + num (r.before, 3)
                       + u8 (": la diferencia no compensa cambiar nada. No se ha tocado nada.");
            break;
        case ape::AlignStatus::noKick:
            r.summary = u8 ("Auto: no llega\nningún kick");
            r.detail = u8 ("No ha llegado ningún golpe de kick al sidechain (o es más débil de -50 dBFS). Comprueba que el kick está enviado "
                           "a la entrada de sidechain del plugin y que el proyecto suena. No se ha tocado nada.");
            break;
        case ape::AlignStatus::kickTooWeak:
            r.summary = u8 ("Auto: el kick no\ntiene graves");
            r.detail = u8 ("El kick del sidechain casi no tiene energía por debajo de 180 Hz (") + num (e.kickLevelDb, 0)
                       + u8 (" dBFS). No hay nada que alinear con el bajo. No se ha tocado nada.");
            break;
        case ape::AlignStatus::bassTooWeak:
            r.summary = u8 ("Auto: el bajo no suena\ncon el kick");
            r.detail = u8 ("Mientras suena el kick, el bajo casi no tiene graves (") + num (e.bassLevelDb, 0)
                       + u8 (" dBFS). Pulsa Auto en una parte donde suenen los dos. No se ha tocado nada.");
            break;
        case ape::AlignStatus::noRelation:
            r.summary = u8 ("Auto: sin relación\nde fase clara");
            r.detail = late + u8 ("Ni la mejor combinación de Delay y polaridad haría que kick y bajo sumen de forma apreciable en graves (")
                       + num (e.predicted, 2) + u8 ("): suenan en frecuencias distintas o su relación cambia. No se ha tocado nada.");
            break;
        case ape::AlignStatus::variesPerHit:
            r.summary = extra[interaction]->load() == 1.0f ? u8 ("Auto: la fase cambia en\ncada golpe (ya lo hace Adaptive)")
                                                           : u8 ("Auto: la fase cambia en\ncada golpe: usa Adaptive");
            r.detail = u8 ("En cada golpe kick y bajo tienen una relación de fase clara (") + num (e.perHitCoherence, 2)
                       + u8 ("), pero cambia de un golpe a otro: el bajo cambia de nota o su oscilador no empieza siempre igual. Un Delay y una "
                             "polaridad fijos no sirven para todos los golpes. ")
                       + (extra[interaction]->load() == 1.0f ? u8 ("Adaptive ya está activado y corrige la fase golpe a golpe.")
                                                             : u8 ("Activa Adaptive (en Interacción): mira cada golpe por adelantado y gira la fase del bajo para cada uno. "
                                                                   "Añade su anticipación como latencia; el DAW la compensa."))
                       + u8 (" No se ha tocado nada.");
            break;
        case ape::AlignStatus::inconsistent:
            r.summary = u8 ("Auto: cada golpe pide\nalgo distinto");
            r.detail = u8 ("La relación entre kick y bajo cambia de un golpe a otro (las notas del bajo cambian o no van a tempo): "
                           "no hay una corrección que sirva para todos. No se ha tocado nada.");
            break;
        case ape::AlignStatus::cancelled:
            r.summary = u8 ("Auto: cancelado");
            r.detail = u8 ("Se soltó Auto antes de terminar. No se ha tocado nada.");
            break;
        default:
            r.summary = {};
            r.detail = {};
            break;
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
    params.phaseLock = get (extra[adaptLock]) > 0.5f;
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

int ApeScapeProcessor::collectLiveKicks (const ape::TransportInfo& transport, double loopEnd, int numSamples) noexcept
{
    if (! transport.playing || ! transport.hasPpq || numSamples <= 0)
    {
        kicksRunning = false;
        return 0;
    }
    const double perSample = transport.bpm / (60.0 * getSampleRate()), start = transport.ppq;
    const double lead = ape::Engine::leadMs * 0.001 * getSampleRate() * perSample;
    constexpr double same = 1.0e-4;         // el margen con que el receptor da por llegado un golpe

    double cursor = kicksScannedTo;
    const bool fresh = ! kicksRunning || std::abs (start - kicksExpected) > 0.02 || cursor < start - 0.25;      // al empezar o al saltar
    if (fresh)
        cursor = start;
    double end = start + numSamples * perSample + lead;
    if (loopEnd > start)
        end = std::min (end, loopEnd - 2.0 * same);     // lo que hay tras el final del bucle no va a sonar

    int count = 0;
    const auto add = [&] (double beat, int velocity)
    {
        if (count + 2 > maxNotesPerBlock)
            return;
        const int offset = juce::jlimit (0, numSamples - 1, (int) std::lround ((beat - lead - start) / perSample));
        noteEvents[(size_t) count++] = { offset, true, (float) velocity / 127.0f };
        noteEvents[(size_t) count++] = { offset, false, 0.0f };
    };
    for (int guard = 0; guard < maxNotesPerBlock; ++guard)
    {
        const auto m = link->at (masterlink::Source::Kick, cursor);
        if (m.busy)                         // se está actualizando: se sigue desde aquí en el bloque siguiente
        {
            kicksScannedTo = cursor;
            kicksExpected = start + numSamples * perSample;
            kicksRunning = ! (fresh && guard == 0);
            return count;
        }
        if (fresh && guard == 0 && m.hasNow && std::abs (m.since) <= same)      // antes de que empiece el clip es negativo
            add (cursor, m.now.velocity);
        if (! m.hasNext || m.until <= 0.0 || cursor + m.until > end + same)
            break;
        cursor += m.until;
        add (cursor, m.next.velocity);
    }
    kicksScannedTo = std::max (cursor, end);
    kicksExpected = start + numSamples * perSample;
    kicksRunning = true;
    return count;
}

ApeScapeProcessor::LiveKick ApeScapeProcessor::liveKickStatus() const
{
    if (kickLive->load() < 0.5f)
        return LiveKick::off;
    if (! link->alive())
        return LiveKick::noDevice;
    return liveKickTrack().isEmpty() ? LiveKick::noTrack : LiveKick::following;
}

juce::String ApeScapeProcessor::liveKickTrack() const { return juce::String::fromUTF8 (link->info().kickTrack.c_str()); }

void ApeScapeProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi)
{
    juce::ScopedNoDenormals noDenormals;
    auto params = readParams();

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
    double loopStart = 0.0, loopEnd = 0.0;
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
            if (position->getIsLooping())
                if (const auto loop = position->getLoopPoints())
                {
                    loopStart = loop->ppqStart;
                    loopEnd = loop->ppqEnd;
                }
            if (const auto signature = position->getTimeSignature())
            {
                timeSigNumerator.store (signature->numerator, std::memory_order_relaxed);
                timeSigDenominator.store (signature->denominator, std::memory_order_relaxed);
            }
        }
    transport.bpm = lastBpm;
    hostPlaying.store (transport.playing, std::memory_order_relaxed);
    if (const int version = sectionTableVersion.load (std::memory_order_acquire); version != audioSectionVersion)
    {
        const juce::SpinLock::ScopedTryLockType guard (sectionTableLock);
        if (guard.isLocked())               // si se está escribiendo, en el bloque siguiente
        {
            audioSectionTable = sectionTable;
            audioSectionVersion = version;
        }
    }
    params.sections = { &audioSectionTable, loopStart, loopEnd };
    if (params.mode == ape::TriggerMode::midi && kickLive->load (std::memory_order_relaxed) > 0.5f && link->alive())
    {
        numNotes = collectLiveKicks (transport, loopEnd, buffer.getNumSamples());
        params.midiHold = false;        // MASTER LINK da el momento y la fuerza de cada golpe, no su duración
    }
    else
        kicksRunning = false;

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
    audioSamplesProcessed.fetch_add (numSamples, std::memory_order_relaxed);     // para saber, desde Auto, si el audio corre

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
    songPosition.store (transport.playing ? freePpq : transport.hasPpq ? transport.ppq : -1.0e9, std::memory_order_relaxed);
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
    state.setProperty ("sectionsView", sectionsView, nullptr);
    {
        const juce::ScopedLock guard (sectionsLock);
        if (sections.on || sections.hasAmounts())
            state.setProperty ("sections", sections.toString(), nullptr);        // del proyecto, como lo aprendido
    }
    state.setProperty ("tourShown", tourShown.load(), nullptr);
    if (learned->count > 0)
        state.setProperty ("learned", learnedToString (*learned), nullptr);      // del proyecto: no va en presets ni en A/B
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
    sectionsView = state.getProperty ("sectionsView", false);
    {
        const juce::ScopedLock guard (sectionsLock);
        sections.fromString (state.getProperty ("sections").toString());
        publishSections();
    }
    tourShown = (bool) state.getProperty ("tourShown", true);     // sin la propiedad: proyecto de antes de la ayuda
    if (! learnedFromString (state.getProperty ("learned").toString(), *learned))
        *learned = {};
    engine.setLearnedTable (*learned);
    engine.resetLearnedCounters();
    learnMessage = {};
    learnDetail = {};
    auto copy = state.createCopy();
    copy.removeProperty ("learned", nullptr);
    copy.removeProperty ("sections", nullptr);
    applyState (copy);
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new ApeScapeProcessor();
}
