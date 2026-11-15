#include "PluginProcessor.h"

namespace
{
// Los identificadores de parámetro son contrato con los proyectos guardados: no se renombran nunca.
juce::String stageId (int stage, const char* name) { return "s" + juce::String (stage + 1) + "_" + name; }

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
    for (int s = 0; s < ape::numStages; ++s)
    {
        // Los textos con acentos pasan por text(): un literal estrecho se leería como Latin-1.
        const auto label = "Etapa " + juce::String (s + 1) + " ";
        layout.add (std::make_unique<juce::AudioParameterBool> (juce::ParameterID { stageId (s, "on"), 1 }, label + "Activa", s == 0));
        layout.add (std::make_unique<juce::AudioParameterFloat> (juce::ParameterID { stageId (s, "mix"), 1 }, label + "Mix",
                                                                 juce::NormalisableRange<float> (0.0f, 100.0f, 0.01f), s == 0 ? 100.0f : 0.0f,
                                                                 juce::AudioParameterFloatAttributes().withLabel ("%")));
        layout.add (std::make_unique<juce::AudioParameterChoice> (juce::ParameterID { stageId (s, "rate"), 1 }, label + text ("División"), rateNames(), defaultRate));
        layout.add (std::make_unique<juce::AudioParameterFloat> (juce::ParameterID { stageId (s, "pos"), 1 }, label + text ("Posición"),
                                                                 juce::NormalisableRange<float> (-1.0f, 1.0f, 0.0001f), 0.0f));
    }
    layout.add (std::make_unique<juce::AudioParameterBool> (juce::ParameterID { "proto_lookahead", 1 }, text ("Prototipo: anticipación 8 ms"), false));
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
        h.on = parameters.getRawParameterValue (stageId (s, "on"));
        h.mix = parameters.getRawParameterValue (stageId (s, "mix"));
        h.rate = parameters.getRawParameterValue (stageId (s, "rate"));
        h.position = parameters.getRawParameterValue (stageId (s, "pos"));
    }
    lookahead = parameters.getRawParameterValue ("proto_lookahead");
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
    ape::EngineParams params;
    for (int s = 0; s < ape::numStages; ++s)
    {
        const auto& h = stageHandles[(size_t) s];
        auto& stage = params.stages[(size_t) s];
        stage.on = h.on->load (std::memory_order_relaxed) > 0.5f;
        stage.mix = h.mix->load (std::memory_order_relaxed) * 0.01f;
        stage.beatsPerCycle = rateBeats ((int) h.rate->load (std::memory_order_relaxed));
        stage.position = (double) h.position->load (std::memory_order_relaxed);
    }
    params.lookahead = lookahead->load (std::memory_order_relaxed) > 0.5f;
    return params;
}

void ApeScapeProcessor::prepareToPlay (double sampleRate, int samplesPerBlock)
{
    engine.prepare (sampleRate, samplesPerBlock);
    reportedLatency = engine.latencySamples (readParams());
    setLatencySamples (reportedLatency);
}

void ApeScapeProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi)
{
    juce::ScopedNoDenormals noDenormals;
    midi.clear();   // el disparo MIDI llega en la Fase 6

    const auto params = readParams();

    ape::TransportInfo transport;
    if (auto* head = getPlayHead())
        if (const auto position = head->getPosition())
        {
            if (const auto bpm = position->getBpm())
                transport.bpm = *bpm;
            if (const auto ppq = position->getPpqPosition())
            {
                transport.ppq = *ppq;
                transport.hasPpq = true;
            }
            transport.playing = position->getIsPlaying();
        }

    auto mainBus = getBusBuffer (buffer, true, 0);
    float* channels[ape::maxChannels] = {};
    const int numChannels = juce::jmin (mainBus.getNumChannels(), ape::maxChannels);
    for (int c = 0; c < numChannels; ++c)
        channels[c] = mainBus.getWritePointer (c);

    engine.process (channels, numChannels, buffer.getNumSamples(), transport, params);

    // El cambio de latencia se declara al DAW; el aviso sale del hilo de audio sin bloquear.
    const int latency = engine.latencySamples (params);
    if (latency != reportedLatency)
    {
        reportedLatency = latency;
        setLatencySamples (latency);
    }
}

juce::AudioProcessorEditor* ApeScapeProcessor::createEditor()
{
    return new juce::GenericAudioProcessorEditor (*this);   // interfaz provisional del prototipo
}

void ApeScapeProcessor::getStateInformation (juce::MemoryBlock& destData)
{
    if (const auto xml = parameters.copyState().createXml())
        copyXmlToBinary (*xml, destData);
}

void ApeScapeProcessor::setStateInformation (const void* data, int sizeInBytes)
{
    if (const auto xml = getXmlFromBinary (data, sizeInBytes))
        if (xml->hasTagName (parameters.state.getType()))
            parameters.replaceState (juce::ValueTree::fromXml (*xml));
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new ApeScapeProcessor();
}
