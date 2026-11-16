// Envoltorio del plugin: traduce buses, parámetros, transporte y MIDI del DAW al motor ape::Engine.
#pragma once

#include "../dsp/Engine.h"
#include "Presets.h"
#include "ScopeData.h"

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

    /** Último resultado del ajuste automático (Auto). */
    ape::AutoAlignResult getLastAutoAlign() const noexcept { return lastAutoAlign; }

    void prepareToPlay (double sampleRate, int samplesPerBlock) override;
    void releaseResources() override {}
    bool isBusesLayoutSupported (const BusesLayout& layouts) const override;
    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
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
    const juce::String getProgramName (int) override { return {}; }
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

    /** Comparación A/B: dos copias completas del plugin. Cambiar guarda la actual y carga la otra. */
    int getAbSlot() const noexcept { return abSlot; }
    void switchAb (int slot);
    void copyAbToOther();

    /** Estado de la ventana, guardado con el proyecto. */
    int uiWidth = 0;
    int selectedStage = 0;
    bool scopeView = false;
    juce::String presetName;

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
    double freePpq = 0.0;
    bool autoAlignPending = false;
    ape::AutoAlignResult lastAutoAlign;

    static constexpr int maxNotesPerBlock = 256;
    std::array<ape::NoteEvent, maxNotesPerBlock> noteEvents;
    int reportedLatency = 0;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (ApeScapeProcessor)
};
