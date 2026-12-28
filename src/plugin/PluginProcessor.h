// Envoltorio del plugin: traduce buses, parámetros, transporte y MIDI del DAW al motor ape::Engine.
#pragma once

#include "../dsp/Engine.h"
#include "../link/MasterLink.h"
#include "Presets.h"
#include "FactoryPresets.h"
#include "ScopeData.h"
#include "Sections.h"

#include <juce_audio_processors/juce_audio_processors.h>

class ApeScapeProcessor final : public juce::AudioProcessor,
                                private juce::Timer
{
public:
    ApeScapeProcessor();
    ~ApeScapeProcessor() override { stopTimer(); }

    /** Coherencia entre kick y bajo por debajo de 200 Hz, de -1 a 1, para el indicador de la interfaz. */
    float getCorrelation() const noexcept { return engine.correlation(); }

    /** Medidores para la interfaz: picos de kick y salida, pico real, reducción del Ceiling y correlación. */
    ape::MeterReadings getMeters() const noexcept { return engine.meters(); }
    void requestTruePeak (bool wanted) noexcept { engine.requestTruePeak (wanted); }

    /** Auto (Alineación): en qué está y qué salió la última vez. Todo en el hilo de mensajes. */
    struct AutoAlignReport
    {
        bool running = false;
        ape::AlignStatus status = ape::AlignStatus::none;
        ape::AlignEstimate estimate;          // el análisis (propuesta, nivel, relación temporal, fase en graves...)
        bool applied = false;                 // la corrección se aplicó y se quedó
        float delayMs = 0.0f;                 // lo que quedó puesto
        bool invert = false;
        float before = 0.0f, after = 0.0f;    // coherencia en graves medida a la salida, antes y después
        bool measuredAfter = false;
        juce::String summary, detail;         // para la etiqueta (corto) y su explicación (largo)
    };
    const AutoAlignReport& getLastAutoAlign() const noexcept { return autoReport; }

    /** Aprender (Adaptive): graba 4 u 8 compases con el proyecto sonando y decide de antemano el giro de cada golpe.
        La tabla se guarda con el proyecto (no con los presets ni con A/B). Todo en el hilo de mensajes. */
    struct LearnReport
    {
        bool running = false;
        float progress = 0.0f;                // 0..1 mientras graba
        bool hasTable = false;
        int bars = 0, hits = 0;
        int used = 0, missed = 0;             // golpes reconocidos y no reconocidos desde que se aprendió o se cargó
        int usability = 0;                    // 1 = se puede usar; 2 = otra anticipación; 3 = otro tempo
        juce::String summary, detail;
    };
    void startLearning (int bars);
    void cancelLearning();
    void forgetLearned();
    LearnReport getLearnReport() const;
    const ape::LearnedTable& getLearnedTable() const noexcept { return *learned; }

    void prepareToPlay (double sampleRate, int samplesPerBlock) override;
    void releaseResources() override { traceSummary ("release"); }
    bool isBusesLayoutSupported (const BusesLayout& layouts) const override;
    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    void processBlockBypassed (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    using juce::AudioProcessor::processBlock;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return "apeSCape"; }
    bool acceptsMidi() const override { return true; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override { return 0.0; }

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return "apeSCape"; }     // VST3 exige que el programa tenga nombre
    void changeProgramName (int, const juce::String&) override {}

    void getStateInformation (juce::MemoryBlock& destData) override;
    void setStateInformation (const void* data, int sizeInBytes) override;

    juce::AudioProcessorValueTreeState parameters;

    /** Negras por ciclo de cada división rítmica, en el mismo orden que el parámetro de división. */
    static const juce::StringArray& rateNames();
    static double rateBeats (int index);

    /** Forma personalizada de una etapa. Solo desde el hilo de mensajes (interfaz o carga de estado). */
    const ape::Shape& getCustomShape (int stage) const noexcept { return customShapes[(size_t) stage]; }
    void setCustomShape (int stage, const ape::Shape& shape);

    // --- Para la interfaz (todo desde el hilo de mensajes, salvo `scope`, que escribe el audio)
    ScopeData scope;
    PresetFolder presets { "Presets", ".apepreset" };
    PresetFolder shapePresets { "Formas", ".apeforma" };

    /** Todo el plugin como texto XML (lo que guarda un preset global) y su carga. */
    juce::String getStateAsXml();
    bool setStateFromXml (const juce::String& xml);
    void resetToDefaults();

    /** Carga un preset de fábrica (índice en factoryPresets()): valores por defecto más lo que el preset cambia. */
    bool loadFactoryPreset (int index);

    /** Comparación A/B: dos copias completas del plugin. Cambiar guarda la actual y carga la otra. */
    int getAbSlot() const noexcept { return abSlot; }
    void switchAb (int slot);
    void copyAbToOther();

    /** Estado de la ventana, guardado con el proyecto. */
    int uiWidth = 0;
    int selectedStage = 0;
    bool scopeView = false;
    bool sectionsView = false;         // tapa a las otras dos vistas del visor
    juce::String presetName;

    /** El tour de bienvenida es de la instancia: se abre solo la primera vez que se abre la ventana de una
        instancia nueva y ya nunca más en ella (presets, A/B, cerrar y abrir la ventana, guardar y reabrir el
        proyecto, duplicar la pista). Se guarda con el proyecto, no en los presets. Un proyecto anterior a la
        ayuda cuenta como ya visto: no es una instancia nueva. */
    std::atomic<bool> tourShown { false };

    /** «Kick de Live»: en modo MIDI, los golpes salen de la pista de bombo que elige MASTER LINK, no de las notas que lleguen. */
    enum class LiveKick { off, noDevice, noTrack, following };
    LiveKick liveKickStatus() const;
    juce::String liveKickTrack() const;
    std::shared_ptr<masterlink::Receiver> link = masterlink::Receiver::shared();

    /** Cantidad de sidechain por sección de la canción (localizadores y escenas que cuenta MASTER LINK). Se guarda con el proyecto, no con los
        presets ni con A/B. Todo en el hilo de mensajes. */
    struct SectionsReport
    {
        bool on = false;
        Sections::State state = Sections::State::noDevice;
        std::vector<Sections::Row> rows;
    };
    SectionsReport getSections();
    void setSectionsOn (bool shouldBeOn);
    void setSectionAmount (const SectionId& id, float amount, bool finished);
    void resetSectionAmounts();
    void sectionsEdited();             // avisa al DAW de que el proyecto ha cambiado

    /** Aviso a la interfaz de que el estado ha cambiado entero (preset, A/B, carga de proyecto). */
    std::function<void()> onStateReplaced;

    /** Texto de una forma ("x,y,curva;x,y,curva;…"), para el estado del proyecto y los presets de forma. */
    static juce::String shapeToString (const ape::Shape& shape);
    static ape::Shape shapeFromString (const juce::String& text);

private:
    static juce::AudioProcessorValueTreeState::ParameterLayout createLayout();
    ape::EngineParams readParams() const noexcept;
    std::atomic<float>* raw (const juce::String& id) const { return parameters.getRawParameterValue (id); }

    struct StageHandles
    {
        std::atomic<float>* on = nullptr;
        std::atomic<float>* mix = nullptr;
        std::atomic<float>* rate = nullptr;
        std::atomic<float>* position = nullptr;
        std::atomic<float>* shape = nullptr;
        std::atomic<float>* curve = nullptr;
    };

    ape::Engine engine;
    std::array<StageHandles, ape::numStages> stageHandles;
    std::array<ape::Shape, ape::numStages> customShapes;
    std::atomic<float>* mode = nullptr;
    std::atomic<float>* velocityDepth = nullptr;
    std::atomic<float>* midiHold = nullptr;
    std::atomic<float>* kickLive = nullptr;
    std::atomic<float>* detAlgorithm = nullptr;
    std::atomic<float>* detSource = nullptr;
    std::atomic<float>* detSensitivity = nullptr;
    std::atomic<float>* detThreshold = nullptr;
    std::atomic<float>* detHighPass = nullptr;
    std::atomic<float>* detLowPass = nullptr;
    std::atomic<float>* detMinInterval = nullptr;
    std::atomic<float>* detGroup = nullptr;
    std::atomic<float>* detShift = nullptr;
    std::atomic<float>* detLookahead = nullptr;
    std::atomic<float>* detDynamic = nullptr;

    // Parámetros de la Fase 7, por índice (los identificadores están en PluginProcessor.cpp, en el mismo orden).
    enum Extra
    {
        alignDelay, alignPhase, alignInvert, alignAuto, interaction, adaptLook,
        specAmount, specMaxCut, specRelease, specThreshold, specFocus, specSmooth,
        ringType, ringAmount, ringSmooth, ringSens,
        mbOn, mbLow, mbHigh, mbSlope, mbSolo,
        duckTarget, mix, outGain, monoOn, monoHz, monoSlope, width,
        ceilMode, ceilLevel, ceilSoft, ceilLook, ceilRelease, ceilOversample,
        adaptLock,
        numExtra
    };
    std::array<std::atomic<float>*, numExtra> extra {};

    void timerCallback() override;
    juce::ValueTree buildState();
    void applyState (const juce::ValueTree& state);
    juce::String abStates[2];
    int abSlot = 0;
    int scopeColumn[4] = { -1, -1, -1, -1 };
    std::vector<float> kickHistory { 0.0f };
    int kickWrite = 0, waveWrite = 0;
    double freePpq = 0.0, lastBpm = 120.0;
    // Auto: grabar golpes -> analizar -> aplicar -> volver a medir (y deshacer si no mejoró).
    enum class AutoStage { idle, capturing, verifying };
    AutoStage autoStage = AutoStage::idle;
    double autoStageStartedMs = 0.0;
    float autoPreviousDelay = 0.0f, autoPreviousPhase = 0.0f;
    bool autoPreviousInvert = false;
    AutoAlignReport autoReport;
    std::unique_ptr<ape::LearnedTable> learned = std::make_unique<ape::LearnedTable>();   // la que está en uso (hilo de mensajes)
    bool learning = false;
    juce::String learnMessage, learnDetail;
    void learnTick();
    static juce::String learnedToString (const ape::LearnedTable& table);
    static bool learnedFromString (const juce::String& text, ape::LearnedTable& table);
    std::atomic<int> timeSigNumerator { 4 }, timeSigDenominator { 4 };
    void autoAlignTick();
    void finishAutoAlign (ape::AlignStatus status);
    bool audioStalled (double nowMs);
    std::atomic<juce::int64> audioSamplesProcessed { 0 };
    juce::int64 autoLastAudioCount = 0;
    double autoLastAudioMs = 0.0;
    void setParameterFromUi (const char* paramId, float value);

    static constexpr int maxNotesPerBlock = 256;
    std::array<ape::NoteEvent, maxNotesPerBlock> noteEvents;
    /** Los golpes de Live que caen en este bloque, como notas. Se conocen de antemano: el ducking empieza 3 ms antes de cada uno. */
    int collectLiveKicks (const ape::TransportInfo&, double loopEnd, int numSamples) noexcept;
    // Secciones: el modelo, con su cerrojo (mensajes y carga de estado), y la tabla que copia el audio.
    juce::CriticalSection sectionsLock;
    Sections sections;
    void sectionsTick();
    void publishSections();            // con sectionsLock tomado
    juce::SpinLock sectionTableLock;
    ape::SectionTable sectionTable, audioSectionTable;
    std::atomic<int> sectionTableVersion { 0 };
    int audioSectionVersion = 0;
    std::atomic<bool> hostPlaying { false };
    std::atomic<double> songPosition { -1.0e9 };             // dónde está la canción; con ella parada no avanza (`playPosition` sí)
    double kicksScannedTo = 0.0, kicksExpected = 0.0;       // en pulsos de la canción
    bool kicksRunning = false;
    int reportedLatency = 0;           // la que usa el hilo de audio; al DAW se le declara desde el hilo de mensajes

    // Entrada retrasada `reportedLatency` muestras: lo que suena con el bypass del DAW, para que no se mueva en el tiempo.
    std::array<std::vector<float>, ape::maxChannels> bypassHistory;
    int bypassWrite = 0;
    void feedBypass (juce::AudioBuffer<float>& mainBus, bool replaceWithDelayed) noexcept;
    void declareLatency();

    // Traza de diagnóstico (solo si existe la variable de entorno APESCAPE_TRACE al cargar el plugin).
    struct Trace
    {
        bool enabled = false;
        std::atomic<bool> preparing { false }, processing { false };
        std::atomic<int> overlaps { 0 };
        juce::int64 blocks = 0, samples = 0, lastThread = 0;
        double lastBpm = 0.0;
        bool lastPlaying = false;
        int lastSize = 0, changes = 0;
        float peakIn = 0.0f, peakOut = 0.0f, peakKick = 0.0f;
        void write (const juce::String& line) const;
    } trace;
    void traceSummary (const char* when);

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (ApeScapeProcessor)
};
