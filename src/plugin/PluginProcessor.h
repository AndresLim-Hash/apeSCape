// Envoltorio del plugin: traduce buses, parámetros, transporte y MIDI del DAW al motor ape::Engine.
#pragma once

#include "../dsp/Engine.h"

#include <juce_audio_processors/juce_audio_processors.h>

class ApeScapeProcessor final : public juce::AudioProcessor
{
public:
    ApeScapeProcessor();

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

    /** Negras por ciclo de cada división rítmica, en el mismo orden que el parámetro "rate". */
    static const juce::StringArray& rateNames();
    static double rateBeats (int index);

private:
    static juce::AudioProcessorValueTreeState::ParameterLayout createLayout();
    ape::EngineParams readParams() const noexcept;

    struct StageHandles
    {
        std::atomic<float>* on = nullptr;
        std::atomic<float>* mix = nullptr;
        std::atomic<float>* rate = nullptr;
        std::atomic<float>* position = nullptr;
    };

    ape::Engine engine;
    std::array<StageHandles, ape::numStages> stageHandles;
    std::atomic<float>* lookahead = nullptr;
    int reportedLatency = 0;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (ApeScapeProcessor)
};
