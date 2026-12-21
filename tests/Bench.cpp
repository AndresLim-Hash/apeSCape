// Banco de rendimiento: coste de CPU del plugin real por configuración, tamaño de bloque, frecuencia e instancias,
// peor bloque (lo que importa para no dar chasquidos) y coste de la ventana abierta.
// Uso: ApeBench.exe [rapido]

#include "../src/plugin/PluginProcessor.h"
#include "../src/ui/PluginEditor.h"
#include "TestSignals.h"

#include <cstdio>
#include <thread>

#if JUCE_WINDOWS
 #include <windows.h>
#endif

namespace
{
using Settings = std::vector<std::pair<const char*, float>>;

struct Head final : juce::AudioPlayHead
{
    double rate = 48000.0;
    juce::int64 samples = 0;
    juce::Optional<PositionInfo> getPosition() const override
    {
        PositionInfo info;
        info.setBpm (120.0);
        info.setTimeInSamples (samples);
        info.setPpqPosition ((double) samples / rate * 2.0);
        info.setIsPlaying (true);
        return info;
    }
};

struct Instance
{
    std::unique_ptr<ApeScapeProcessor> owner = std::make_unique<ApeScapeProcessor>();
    ApeScapeProcessor& p = *owner;
    Head head;
    double rate;
    int block;
    juce::AudioBuffer<float> source, work;
    juce::MidiBuffer midi;

    Instance (double sampleRate, int blockSize, const Settings& settings) : rate (sampleRate), block (blockSize)
    {
        head.rate = rate;
        p.setPlayHead (&head);
        p.setRateAndBufferSizeDetails (rate, block);
        for (const auto& [id, value] : settings)
            if (auto* param = p.parameters.getParameter (id))
                param->setValueNotifyingHost (param->convertTo0to1 (value));
            else
                std::printf ("!! no existe %s\n", id);
        p.prepareToPlay (rate, block);

        // Dos segundos de material que se repite: bajo con armónicos y algo de ruido, kick en el sidechain.
        const int length = (int) (2.0 * rate);
        const auto kick = testsignals::make ("kick", rate, 2.5).audio;
        source.setSize (4, length);
        juce::Random random (1);
        for (int i = 0; i < length; ++i)
        {
            const double t = (double) i / rate;
            const float bass = (float) (0.4 * std::sin (testsignals::twoPi * 55.0 * t) + 0.2 * std::sin (testsignals::twoPi * 165.0 * t)
                                        + 0.1 * std::sin (testsignals::twoPi * 1320.0 * t)) + 0.05f * (random.nextFloat() - 0.5f);
            source.setSample (0, i, bass);
            source.setSample (1, i, bass * 0.8f + 0.03f * (random.nextFloat() - 0.5f));
            source.setSample (2, i, kick[(size_t) i]);
            source.setSample (3, i, kick[(size_t) i]);
        }
        work.setSize (4, block);
    }

    /** Procesa un bloque y devuelve lo que ha tardado, en segundos. */
    double step()
    {
        const int at = (int) (head.samples % (source.getNumSamples() - block));
        for (int c = 0; c < 4; ++c)
            work.copyFrom (c, 0, source, c, at, block);
        const auto start = juce::Time::getHighResolutionTicks();
        p.processBlock (work, midi);
        const auto end = juce::Time::getHighResolutionTicks();
        head.samples += block;
        return juce::Time::highResolutionTicksToSeconds (end - start);
    }
};

struct Result { double percent = 0.0, worstPercent = 0.0; };

/** Porcentaje de un núcleo en tiempo real: media (la mejor de tres pasadas) y peor bloque. */
Result measure (double rate, int block, const Settings& settings, double seconds, bool truePeak = false)
{
    Instance instance (rate, block, settings);
    instance.p.requestTruePeak (truePeak);
    const int blocks = (int) (seconds * rate / block);
    const double blockSeconds = (double) block / rate;
    for (int i = 0; i < blocks / 4; ++i)
        instance.step();                     // calentamiento

    Result result { 1.0e9, 0.0 };
    std::vector<double> times ((size_t) blocks);
    for (int pass = 0; pass < 3; ++pass)
    {
        double total = 0.0;
        for (int i = 0; i < blocks; ++i)
            total += times[(size_t) i] = instance.step();
        result.percent = std::min (result.percent, 100.0 * total / (blocks * blockSeconds));
        // Peor bloque: percentil 99,9 para no contar las interrupciones del sistema.
        std::sort (times.begin(), times.end());
        const double high = times[(size_t) std::min (blocks - 1, (int) (blocks * 0.999))];
        result.worstPercent = pass == 0 ? 100.0 * high / blockSeconds : std::min (result.worstPercent, 100.0 * high / blockSeconds);
    }
    return result;
}

struct Config { const char* name; Settings settings; };

std::vector<Config> configs()
{
    const Settings heavy = { { "trigger_mode", 2.0f }, { "interaction", 2.0f }, { "mb_on", 1.0f }, { "mb_slope", 3.0f },
                             { "s2_on", 1.0f }, { "s2_mix", 60.0f }, { "s3_on", 1.0f }, { "s3_mix", 60.0f }, { "s4_on", 1.0f }, { "s4_mix", 40.0f },
                             { "mono_on", 1.0f }, { "width", 130.0f }, { "ceil_mode", 2.0f }, { "ceil_os", 1.0f }, { "align_phase", 45.0f },
                             { "align_delay", 3.0f } };
    return {
        { "Sync, 1 etapa (por defecto)", {} },
        { "Sync, 4 etapas", { { "s2_on", 1.0f }, { "s2_mix", 60.0f }, { "s3_on", 1.0f }, { "s3_mix", 60.0f }, { "s4_on", 1.0f }, { "s4_mix", 40.0f } } },
        { "MIDI", { { "trigger_mode", 1.0f } } },
        { "Audio (detector Clásico)", { { "trigger_mode", 2.0f } } },
        { "Audio (detector Complejo)", { { "trigger_mode", 2.0f }, { "det_algo", 1.0f } } },
        { "Fase manual 45 grados + Delay 3 ms", { { "align_phase", 45.0f }, { "align_delay", 3.0f } } },
        { "Audio + Adaptive", { { "trigger_mode", 2.0f }, { "interaction", 1.0f } } },
        { "Audio + Adaptive + Phase lock", { { "trigger_mode", 2.0f }, { "interaction", 1.0f }, { "adapt_lock", 1.0f } } },
        { "Spectra", { { "interaction", 2.0f } } },
        { "RingMod", { { "interaction", 3.0f } } },
        { "Multibanda 24 dB/oct", { { "mb_on", 1.0f } } },
        { "Multibanda 48 dB/oct", { { "mb_on", 1.0f }, { "mb_slope", 3.0f } } },
        { "Mono Maker + anchura 130 %", { { "mono_on", 1.0f }, { "width", 130.0f } } },
        { "Limitador", { { "ceil_mode", 1.0f } } },
        { "Clip suave sin sobremuestreo", { { "ceil_mode", 2.0f } } },
        { "Clip suave x4", { { "ceil_mode", 2.0f }, { "ceil_os", 1.0f } } },
        { "Todo a la vez (Spectra)", heavy },
    };
}

#if JUCE_WINDOWS
double threadCpuSeconds()
{
    FILETIME created, exited, kernel, user;
    GetThreadTimes (GetCurrentThread(), &created, &exited, &kernel, &user);
    const auto ticks = [] (const FILETIME& t) { return ((unsigned long long) t.dwHighDateTime << 32) | t.dwLowDateTime; };
    return (double) (ticks (kernel) + ticks (user)) * 1.0e-7;
}
#else
double threadCpuSeconds() { return 0.0; }
#endif

/** Coste real del hilo de la interfaz con la ventana abierta y el audio sonando, en % de un núcleo. */
void measureEditor (int width, bool scopeView, const char* name)
{
    Instance instance (48000.0, 256, { { "trigger_mode", 2.0f }, { "mb_on", 1.0f } });
    std::atomic<bool> stop { false };
    std::thread audio ([&]
    {
        // A velocidad real, como en un DAW.
        const auto start = juce::Time::getMillisecondCounterHiRes();
        juce::int64 done = 0;
        while (! stop.load())
        {
            instance.step();
            done += 256;
            const double due = start + 1000.0 * (double) done / 48000.0;
            const double wait = due - juce::Time::getMillisecondCounterHiRes();
            if (wait > 1.0)
                juce::Thread::sleep ((int) wait);
        }
    });

    instance.p.uiWidth = width;
    instance.p.scopeView = scopeView;
    std::unique_ptr<juce::AudioProcessorEditor> editor (instance.p.createEditor());
    editor->setVisible (true);
    editor->addToDesktop (juce::ComponentPeer::windowHasTitleBar);
    editor->setTopLeftPosition (40, 40);
    juce::MessageManager::getInstance()->runDispatchLoopUntil (1500);

    const double cpuBefore = threadCpuSeconds();
    const double wallBefore = juce::Time::getMillisecondCounterHiRes();
    juce::MessageManager::getInstance()->runDispatchLoopUntil (6000);
    const double cpu = threadCpuSeconds() - cpuBefore;
    const double wall = (juce::Time::getMillisecondCounterHiRes() - wallBefore) * 0.001;
    std::printf ("VENTANA | %-34s | %4d x %4d | %5.2f %% de un nucleo\n", name, editor->getWidth(), editor->getHeight(), 100.0 * cpu / wall);
    std::fflush (stdout);

    editor->removeFromDesktop();
    editor.reset();
    stop = true;
    audio.join();
}
}

int main (int argc, char** argv)
{
    juce::ScopedJuceInitialiser_GUI gui;
    const bool quick = argc > 1;
    const double seconds = quick ? 4.0 : 12.0;
    const auto editors = []
    {
        measureEditor (1200, false, "Envolvente, tamano base");
        measureEditor (1200, true, "Scope, tamano base");
        measureEditor (2400, false, "Envolvente, doble (4K)");
        measureEditor (2400, true, "Scope, doble (4K)");
    };
    if (argc > 1 && juce::String (argv[1]) == "ventana")
    {
        editors();
        return 0;
    }

    std::printf ("CONFIGURACION | 48 kHz / 256: media, peor bloque | 96 kHz / 256: media\n");
    for (const auto& config : configs())
    {
        const auto a = measure (48000.0, 256, config.settings, seconds);
        const auto b = measure (96000.0, 256, config.settings, seconds * 0.5);
        std::printf ("CPU | %-36s | %5.2f %% | %5.2f %% | %5.2f %%\n", config.name, a.percent, a.worstPercent, b.percent);
        std::fflush (stdout);
    }

    const auto all = configs().back().settings;
    std::printf ("\nTAMANO DE BLOQUE, todo a la vez, 48 kHz\n");
    for (int block : { 16, 32, 64, 128, 256, 512, 1024, 2048 })
    {
        const auto r = measure (48000.0, block, all, seconds * 0.5);
        std::printf ("BLOQUE | %4d | media %5.2f %% | peor bloque %5.2f %%\n", block, r.percent, r.worstPercent);
        std::fflush (stdout);
    }

    const auto peak = measure (48000.0, 256, {}, seconds * 0.5, true);
    std::printf ("\nPICO REAL | medidor de pico real activo (ventana abierta), por defecto | %5.2f %%\n", peak.percent);

    std::printf ("\nINSTANCIAS, 48 kHz / 256, cada una en su hilo a velocidad maxima (tiempo total / audio generado)\n");
    for (const auto& [label, settings] : { std::pair<const char*, Settings> { "por defecto", {} }, { "todo a la vez", all } })
        for (int count : { 1, 8, 16 })
        {
            std::vector<std::unique_ptr<Instance>> instances;
            for (int i = 0; i < count; ++i)
                instances.push_back (std::make_unique<Instance> (48000.0, 256, settings));
            const int blocks = (int) (seconds * 48000.0 / 256.0);
            std::vector<double> busy ((size_t) count, 0.0);
            std::vector<std::thread> threads;
            for (int i = 0; i < count; ++i)
                threads.emplace_back ([&, i]
                {
                    for (int b = 0; b < blocks; ++b)
                        busy[(size_t) i] += instances[(size_t) i]->step();
                });
            for (auto& thread : threads)
                thread.join();
            double total = 0.0, worst = 0.0;
            for (double value : busy)
            {
                total += value;
                worst = std::max (worst, value);
            }
            const double audio = blocks * 256.0 / 48000.0;
            std::printf ("INSTANCIAS | %-14s | %2d | suma %6.2f %% de un nucleo | la mas lenta %5.2f %%\n", label, count, 100.0 * total / audio, 100.0 * worst / audio);
            std::fflush (stdout);
        }

    std::printf ("\n");
    editors();
    return 0;
}
