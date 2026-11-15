// Host de medida: carga un .vst3 como lo haría un DAW y registra lo que se ve desde fuera
// (buses, parámetros, latencia declarada, respuesta a señales de prueba).
// Sirve para evaluar el referente instalado y, después, nuestro propio plugin con el mismo método.
//
//   RefProbe <plugin.vst3> info
//   RefProbe <plugin.vst3> run <salida.wav> [rate=48000] [block=256] [secs=4] [bpm=120]
//            [main=sine55|sine110|impulse|noise|silence|saw55] [sc=kick|impulse|silence]
//            [midi=0|1] [stereo=0|1] ["set:Nombre=0.5" ...] ["txt:Nombre=texto" ...]
//
// El WAV de salida (float 32) lleva 4 canales: entrada principal L, sidechain L, salida L, salida R.

#include <juce_audio_processors/juce_audio_processors.h>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <vector>

namespace
{
void pump (int ms) { juce::MessageManager::getInstance()->runDispatchLoopUntil (ms); }

struct ProbePlayHead final : juce::AudioPlayHead
{
    double bpm = 120.0, rate = 48000.0;
    juce::int64 samplePos = 0;
    bool playing = true;

    juce::Optional<PositionInfo> getPosition() const override
    {
        PositionInfo info;
        const double seconds = (double) samplePos / rate;
        info.setBpm (bpm);
        info.setTimeSignature (TimeSignature { 4, 4 });
        info.setTimeInSamples (samplePos);
        info.setTimeInSeconds (seconds);
        info.setPpqPosition (seconds * bpm / 60.0);
        info.setPpqPositionOfLastBarStart (std::floor (seconds * bpm / 240.0) * 4.0);
        info.setIsPlaying (playing);
        info.setIsRecording (false);
        info.setIsLooping (false);
        return info;
    }
};

void writeWav (const juce::String& path, const std::vector<std::vector<float>>& channels, double rate)
{
    const auto numCh = (uint16_t) channels.size();
    const auto frames = (uint32_t) channels[0].size();
    const uint32_t dataBytes = frames * numCh * 4u;
    std::ofstream out (path.toStdString(), std::ios::binary);
    const auto u32 = [&] (uint32_t v) { out.write ((const char*) &v, 4); };
    const auto u16 = [&] (uint16_t v) { out.write ((const char*) &v, 2); };
    out.write ("RIFF", 4); u32 (36u + dataBytes); out.write ("WAVEfmt ", 8);
    u32 (16); u16 (3); u16 (numCh); u32 ((uint32_t) rate); u32 ((uint32_t) rate * numCh * 4u); u16 ((uint16_t) (numCh * 4)); u16 (32);
    out.write ("data", 4); u32 (dataBytes);
    for (uint32_t i = 0; i < frames; ++i)
        for (uint16_t c = 0; c < numCh; ++c)
            out.write ((const char*) &channels[c][i], 4);
}

juce::AudioProcessorParameter* findParam (juce::AudioPluginInstance& p, const juce::String& name)
{
    if (name.startsWith ("#"))   // por índice: hay nombres repetidos (uno por etapa)
        return p.getParameters()[name.substring (1).getIntValue()];

    for (auto* param : p.getParameters())
        if (param->getName (128).equalsIgnoreCase (name))
            return param;
    return nullptr;
}

void describeBuses (juce::AudioPluginInstance& p)
{
    for (const bool isInput : { true, false })
        for (int i = 0; i < p.getBusCount (isInput); ++i)
        {
            auto* bus = p.getBus (isInput, i);
            std::printf ("BUS %s %d \"%s\" canales=%d activo=%d defecto=%s\n", isInput ? "in" : "out", i, bus->getName().toRawUTF8(),
                         bus->getNumberOfChannels(), (int) bus->isEnabled(), bus->getDefaultLayout().getDescription().toRawUTF8());
        }
}

void info (juce::AudioPluginInstance& p, const juce::PluginDescription& d)
{
    std::printf ("NOMBRE %s | FABRICANTE %s | VERSION %s | CATEGORIA %s | INSTRUMENTO %d\n", d.name.toRawUTF8(), d.manufacturerName.toRawUTF8(),
                 d.version.toRawUTF8(), d.category.toRawUTF8(), (int) d.isInstrument);
    std::printf ("MIDI in=%d out=%d | LATENCIA %d | COLA %.3f s | PARAMS %d\n", (int) p.acceptsMidi(), (int) p.producesMidi(),
                 p.getLatencySamples(), p.getTailLengthSeconds(), p.getParameters().size());
    describeBuses (p);

    for (auto* param : p.getParameters())
    {
        juce::String texts;
        for (const float v : { 0.0f, 0.25f, 0.5f, 0.75f, 1.0f })
            texts << "[" << param->getText (v, 64) << "] ";
        std::printf ("P %3d | %-34s | def=%.4f (%s) | pasos=%d disc=%d auto=%d | ud=%s | %s\n", param->getParameterIndex(),
                     param->getName (128).toRawUTF8(), param->getDefaultValue(), param->getText (param->getDefaultValue(), 64).toRawUTF8(),
                     param->getNumSteps(), (int) param->isDiscrete(), (int) param->isAutomatable(), param->getLabel().toRawUTF8(), texts.toRawUTF8());
    }
}

int run (juce::AudioPluginInstance& p, const juce::StringArray& args)
{
    double rate = 48000.0, secs = 4.0, bpm = 120.0;
    int block = 256;
    bool midi = false, stereo = true;
    juce::String mainKind = "sine55", scKind = "kick";
    const juce::String outPath = args[0];

    for (int i = 1; i < args.size(); ++i)
    {
        const auto key = args[i].upToFirstOccurrenceOf ("=", false, false);
        const auto value = args[i].fromFirstOccurrenceOf ("=", false, false);
        if (key == "rate") rate = value.getDoubleValue();
        else if (key == "block") block = value.getIntValue();
        else if (key == "secs") secs = value.getDoubleValue();
        else if (key == "bpm") bpm = value.getDoubleValue();
        else if (key == "main") mainKind = value;
        else if (key == "sc") scKind = value;
        else if (key == "midi") midi = value.getIntValue() != 0;
        else if (key == "stereo") stereo = value.getIntValue() != 0;
    }

    p.enableAllBuses();
    ProbePlayHead head;
    head.bpm = bpm;
    head.rate = rate;
    p.setPlayHead (&head);
    p.setRateAndBufferSizeDetails (rate, block);
    p.prepareToPlay (rate, block);
    describeBuses (p);

    for (int i = 1; i < args.size(); ++i)
    {
        const bool asText = args[i].startsWith ("txt:");
        if (! asText && ! args[i].startsWith ("set:"))
            continue;
        const auto body = args[i].substring (4);
        const auto name = body.upToLastOccurrenceOf ("=", false, false);
        const auto value = body.fromLastOccurrenceOf ("=", false, false);
        if (auto* param = findParam (p, name))
        {
            param->setValueNotifyingHost (asText ? param->getValueForText (value) : value.getFloatValue());
            std::printf ("SET %s -> %.4f (%s)\n", name.toRawUTF8(), param->getValue(), param->getCurrentValueAsText().toRawUTF8());
        }
        else
            std::printf ("SET %s -> NO EXISTE\n", name.toRawUTF8());
    }
    pump (300);

    const int totalIn = p.getTotalNumInputChannels(), totalOut = p.getTotalNumOutputChannels();
    const int mainCh = p.getBusCount (true) > 0 ? p.getBus (true, 0)->getNumberOfChannels() : 0;
    const int scCh = totalIn - mainCh;
    const int frames = (int) (secs * rate);
    const double beat = 60.0 / bpm * rate;
    std::printf ("CANALES in=%d (principal %d, sidechain %d) out=%d | LATENCIA tras preparar %d\n", totalIn, mainCh, scCh, totalOut, p.getLatencySamples());

    std::vector<std::vector<float>> rec (4, std::vector<float> ((size_t) frames, 0.0f));
    juce::AudioBuffer<float> buffer (std::max (totalIn, totalOut), block);
    juce::Random rng (11);
    double sawPhase = 0.0;
    int lastLatency = p.getLatencySamples();
    juce::int64 processTicks = 0;

    for (int start = 0; start < frames; start += block)
    {
        const int n = std::min (block, frames - start);
        buffer.clear();
        juce::MidiBuffer midiBuffer;

        for (int i = 0; i < n; ++i)
        {
            const int s = start + i;
            const double t = (double) s / rate;
            const double sinceBeat = std::fmod ((double) s, beat) / rate;

            float m = 0.0f;
            if (mainKind == "sine55") m = 0.5f * (float) std::sin (juce::MathConstants<double>::twoPi * 55.0 * t);
            else if (mainKind == "sine110") m = 0.5f * (float) std::sin (juce::MathConstants<double>::twoPi * 110.0 * t);
            else if (mainKind == "impulse") m = (s == (int) (rate * 0.5)) ? 1.0f : 0.0f;
            else if (mainKind == "noise") m = 0.25f * (rng.nextFloat() * 2.0f - 1.0f);
            else if (mainKind == "dc") m = 0.5f;
            else if (mainKind == "saw55") { sawPhase = std::fmod (sawPhase + 55.0 / rate, 1.0); m = 0.4f * (float) (2.0 * sawPhase - 1.0); }

            float k = 0.0f;
            if (scKind == "kick")   // barrido 160 -> 50 Hz con caída de 180 ms, en cada negra
            {
                const double f0 = 50.0, f1 = 160.0, tau = 0.03;
                const double phase = juce::MathConstants<double>::twoPi * (f0 * sinceBeat + (f1 - f0) * tau * (1.0 - std::exp (-sinceBeat / tau)));
                k = 0.9f * (float) (std::sin (phase) * std::exp (-sinceBeat / 0.18));
            }
            else if (scKind == "impulse") k = (std::fmod ((double) s, beat) < 1.0) ? 1.0f : 0.0f;

            rec[0][(size_t) s] = m;
            rec[1][(size_t) s] = k;
            for (int c = 0; c < mainCh; ++c)
                buffer.setSample (c, i, (c == 1 && ! stereo) ? 0.0f : m);
            for (int c = 0; c < scCh; ++c)
                buffer.setSample (mainCh + c, i, k);

            if (midi && std::fmod ((double) s, beat) < 1.0)
                midiBuffer.addEvent (juce::MidiMessage::noteOn (1, 36, 0.8f), i);
            if (midi && std::abs (std::fmod ((double) s, beat) - beat * 0.25) < 0.5)
                midiBuffer.addEvent (juce::MidiMessage::noteOff (1, 36), i);
        }

        juce::AudioBuffer<float> view (buffer.getArrayOfWritePointers(), buffer.getNumChannels(), n);
        const auto before = juce::Time::getHighResolutionTicks();
        p.processBlock (view, midiBuffer);
        processTicks += juce::Time::getHighResolutionTicks() - before;
        head.samplePos += n;

        for (int i = 0; i < n; ++i)
        {
            rec[2][(size_t) (start + i)] = totalOut > 0 ? view.getSample (0, i) : 0.0f;
            rec[3][(size_t) (start + i)] = totalOut > 1 ? view.getSample (1, i) : 0.0f;
        }

        if (p.getLatencySamples() != lastLatency)
        {
            lastLatency = p.getLatencySamples();
            std::printf ("LATENCIA cambia a %d en la muestra %d\n", lastLatency, start);
        }
        if ((start / block) % 64 == 0)
            pump (1);
    }

    std::printf ("LATENCIA final %d muestras (%.3f ms)\n", p.getLatencySamples(), 1000.0 * p.getLatencySamples() / rate);
    std::printf ("CPU %.4f %% de tiempo real (1 instancia, 1 hilo, %.0f Hz, bloque %d)\n",
                 100.0 * juce::Time::highResolutionTicksToSeconds (processTicks) / secs, rate, block);
    writeWav (outPath, rec, rate);
    p.releaseResources();
    return 0;
}
}

int main (int argc, char* argv[])
{
    juce::ScopedJuceInitialiser_GUI init;
    std::setvbuf (stdout, nullptr, _IONBF, 0);
    if (argc < 3)
    {
        std::printf ("uso: RefProbe <plugin.vst3> info | run <salida.wav> [opciones]\n");
        return 2;
    }

    juce::VST3PluginFormat format;
    juce::OwnedArray<juce::PluginDescription> found;
    format.findAllTypesForFile (found, juce::String::fromUTF8 (argv[1]));
    if (found.isEmpty())
    {
        std::printf ("ERROR: no se encuentra ningun plugin en %s\n", argv[1]);
        return 1;
    }

    juce::String error;
    auto plugin = format.createInstanceFromDescription (*found[0], 48000.0, 256, error);
    if (plugin == nullptr)
    {
        std::printf ("ERROR al abrir: %s\n", error.toRawUTF8());
        return 1;
    }
    pump (500);

    const juce::String mode (argv[2]);
    if (mode == "info")
    {
        info (*plugin, *found[0]);
        return 0;
    }

    juce::StringArray args;
    for (int i = 3; i < argc; ++i)
        args.add (juce::String::fromUTF8 (argv[i]));
    if (mode == "run" && args.size() >= 1)
        return run (*plugin, args);
    return 2;
}
