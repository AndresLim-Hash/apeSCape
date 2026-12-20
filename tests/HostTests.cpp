// Pruebas de compatibilidad: somete al plugin real (procesador y ventana) a lo que hacen los DAW y los validadores:
// disposiciones de buses, frecuencias y tamaños de bloque raros, transporte anómalo, estado, bypass, parámetros al azar,
// reservas de memoria en el hilo de audio y la ventana abriéndose y cerrándose mientras suena.
// Uso: ApeHostTests.exe

#include "../src/plugin/PluginProcessor.h"
#include "../src/ui/PluginEditor.h"
#include "TestSignals.h"

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <new>
#include <random>
#include <string>
#include <thread>

// --- Contador de reservas de memoria hechas con `new` mientras se procesa audio.
// Límite: no ve las que se hagan directamente con malloc.
namespace
{
thread_local bool inAudioSection = false;
std::atomic<int> audioAllocations { 0 };
}

void* operator new (std::size_t size)
{
    if (inAudioSection)
        audioAllocations.fetch_add (1, std::memory_order_relaxed);
    if (void* p = std::malloc (size != 0 ? size : 1))
        return p;
    throw std::bad_alloc();
}
void* operator new[] (std::size_t size) { return operator new (size); }
void operator delete (void* p) noexcept { std::free (p); }
void operator delete[] (void* p) noexcept { std::free (p); }
void operator delete (void* p, std::size_t) noexcept { std::free (p); }
void operator delete[] (void* p, std::size_t) noexcept { std::free (p); }

namespace
{
int failures = 0;

void check (bool ok, const juce::String& what, const juce::String& detail = {})
{
    std::printf ("[%s] %s  %s\n", ok ? "PASS" : "FAIL", what.toRawUTF8(), detail.toRawUTF8());
    std::fflush (stdout);
    failures += ok ? 0 : 1;
}

void pump (int ms) { juce::MessageManager::getInstance()->runDispatchLoopUntil (ms); }

struct Head final : juce::AudioPlayHead
{
    double rate = 48000.0, bpm = 120.0, ppqOffset = 0.0;
    juce::int64 samples = 0;
    bool playing = true, give = true;

    juce::Optional<PositionInfo> getPosition() const override
    {
        if (! give)
            return {};
        PositionInfo info;
        info.setBpm (bpm);
        info.setTimeInSamples (samples);
        info.setPpqPosition (ppqOffset + (double) samples / rate * bpm / 60.0);
        info.setIsPlaying (playing);
        return info;
    }
};

void setParam (ApeScapeProcessor& p, const char* id, float value)
{
    if (auto* param = p.parameters.getParameter (id))
        param->setValueNotifyingHost (param->convertTo0to1 (value));
    else
        check (false, juce::String ("existe el parámetro ") + id);
}

/** Un plugin preparado como lo deja un DAW, con su transporte y sus señales de prueba. */
struct Rig
{
    std::unique_ptr<ApeScapeProcessor> owner = std::make_unique<ApeScapeProcessor>();     // es grande: fuera de la pila
    ApeScapeProcessor& p = *owner;
    Head head;
    double rate;
    int mainChannels, scChannels;
    std::vector<float> kick;

    Rig (double sampleRate, int preparedBlock, int mainCh = 2, int scCh = 2) : rate (sampleRate), mainChannels (mainCh), scChannels (scCh)
    {
        juce::AudioProcessor::BusesLayout layout;
        const auto set = [] (int n) { return n == 0 ? juce::AudioChannelSet::disabled() : n == 1 ? juce::AudioChannelSet::mono() : juce::AudioChannelSet::stereo(); };
        layout.inputBuses.add (set (mainCh));
        layout.inputBuses.add (set (scCh));
        layout.outputBuses.add (set (mainCh));
        layoutAccepted = p.setBusesLayout (layout);
        head.rate = rate;
        p.setPlayHead (&head);
        p.setRateAndBufferSizeDetails (rate, preparedBlock);
        p.prepareToPlay (rate, preparedBlock);
        kick = testsignals::make ("kick", rate, 4.0).audio;
    }

    bool layoutAccepted = false;
    bool finite = true;
    float peak = 0.0f;
    bool bypassed = false;
    bool impulseOnly = false;          // entrada: un único impulso en la muestra 1000
    std::vector<float> captured;       // canal 0 de la salida

    /** Procesa un bloque de `n` muestras con bajo por la entrada y kick por el sidechain. */
    void block (int n, juce::MidiBuffer* midiIn = nullptr)
    {
        juce::AudioBuffer<float> buffer (mainChannels + scChannels, n);
        for (int i = 0; i < n; ++i)
        {
            const auto at = head.samples + i;
            const double t = (double) at / rate;
            const float bass = impulseOnly ? (at == 1000 ? 1.0f : 0.0f)
                                           : (float) (0.45 * std::sin (testsignals::twoPi * 55.0 * t) + 0.2 * std::sin (testsignals::twoPi * 110.0 * t)
                                                      + 0.08 * std::sin (testsignals::twoPi * 880.0 * t));
            const float k = kick[(size_t) (at % (juce::int64) kick.size())];
            for (int c = 0; c < mainChannels; ++c)
                buffer.setSample (c, i, c == 0 ? bass : bass * 0.9f);
            for (int c = 0; c < scChannels; ++c)
                buffer.setSample (mainChannels + c, i, k);
        }
        juce::MidiBuffer empty;
        auto& midi = midiIn != nullptr ? *midiIn : empty;

        inAudioSection = true;
        if (bypassed)
            p.processBlockBypassed (buffer, midi);
        else
            p.processBlock (buffer, midi);
        inAudioSection = false;

        for (int c = 0; c < mainChannels; ++c)
            for (int i = 0; i < n; ++i)
            {
                const float v = buffer.getSample (c, i);
                finite = finite && std::isfinite (v);
                peak = std::max (peak, std::abs (v));
            }
        for (int i = 0; i < n; ++i)
            captured.push_back (buffer.getSample (0, i));
        head.samples += n;
    }

    void run (double seconds, int n)
    {
        for (juce::int64 done = 0; done < (juce::int64) (seconds * rate); done += n)
            block (n);
    }
};

juce::String db (double linear) { return juce::String (20.0 * std::log10 (std::max (linear, 1.0e-12)), 1) + " dB"; }

// --- 1. Disposiciones de buses

void testLayouts()
{
    for (int mainCh : { 1, 2 })
        for (int scCh : { 0, 1, 2 })
        {
            Rig rig (48000.0, 512, mainCh, scCh);
            setParam (rig.p, "trigger_mode", 2.0f);
            setParam (rig.p, "interaction", 2.0f);
            setParam (rig.p, "mb_on", 1.0f);
            setParam (rig.p, "mono_on", 1.0f);
            rig.run (1.0, 512);
            check (rig.layoutAccepted && rig.finite && rig.peak < 4.0f,
                   "buses: principal " + juce::String (mainCh) + " canal(es), sidechain " + juce::String (scCh), "pico " + db (rig.peak));
        }

    const auto owner = std::make_unique<ApeScapeProcessor>();
    auto& p = *owner;
    juce::AudioProcessor::BusesLayout bad;
    bad.inputBuses.add (juce::AudioChannelSet::stereo());
    bad.inputBuses.add (juce::AudioChannelSet::stereo());
    bad.outputBuses.add (juce::AudioChannelSet::mono());
    check (! p.checkBusesLayoutSupported (bad), "buses: rechaza entrada estéreo con salida mono");
    bad.inputBuses.set (0, juce::AudioChannelSet::create5point1());
    bad.outputBuses.set (0, juce::AudioChannelSet::create5point1());
    check (! p.checkBusesLayoutSupported (bad), "buses: rechaza 5.1");
}

// --- 2. Frecuencias y tamaños de bloque

void testRatesAndBlocks()
{
    for (double rate : { 8000.0, 22050.0, 44100.0, 48000.0, 88200.0, 96000.0, 192000.0 })
    {
        bool ok = true;
        float peak = 0.0f;
        for (int n : { 1, 16, 63, 441, 512, 2048, 8192 })       // 2048 y 8192 superan el bloque anunciado (512), como hace FL Studio
        {
            Rig rig (rate, 512);
            setParam (rig.p, "trigger_mode", 2.0f);
            setParam (rig.p, "interaction", 1.0f);
            setParam (rig.p, "ceil_mode", 2.0f);
            setParam (rig.p, "ceil_os", 1.0f);
            rig.run (n == 1 ? 0.2 : 1.0, n);
            ok = ok && rig.finite && rig.peak < 4.0f;
            peak = std::max (peak, rig.peak);
        }
        check (ok, "frecuencia " + juce::String (rate, 0) + " Hz con bloques de 1 a 8192", "pico " + db (peak));
    }

    Rig rig (48000.0, 512);
    rig.block (0);
    rig.block (0);
    rig.run (0.2, 256);
    check (rig.finite, "bloque de 0 muestras");

    Rig twice (44100.0, 256);
    twice.p.prepareToPlay (96000.0, 1024);       // sin releaseResources en medio
    twice.p.setRateAndBufferSizeDetails (96000.0, 1024);
    twice.rate = twice.head.rate = 96000.0;
    twice.kick = testsignals::make ("kick", 96000.0, 4.0).audio;
    twice.run (0.5, 1024);
    twice.p.releaseResources();
    twice.p.releaseResources();
    twice.p.prepareToPlay (96000.0, 64);
    twice.run (0.5, 64);
    check (twice.finite && twice.peak < 4.0f, "preparar dos veces, liberar dos veces y volver a preparar");
}

// --- 3. El resultado no depende de cómo trocee el DAW el audio

void testBlockIndependence()
{
    const auto render = [] (int mode, int interaction, int pattern)
    {
        Rig rig (48000.0, 512);
        setParam (rig.p, "trigger_mode", (float) mode);
        setParam (rig.p, "interaction", (float) interaction);
        setParam (rig.p, "mb_on", 1.0f);
        std::mt19937 random (7);
        const juce::int64 total = 96000;
        while (rig.head.samples < total)
        {
            int n = pattern == 0 ? 64 : pattern == 1 ? 480 : 1 + (int) (random() % 700);
            n = (int) std::min<juce::int64> (n, total - rig.head.samples);
            rig.block (n);
        }
        return rig.captured;
    };

    for (int mode : { 0, 2 })
        for (int interaction : { 0, 1, 2, 3 })
        {
            const auto a = render (mode, interaction, 0), b = render (mode, interaction, 1), c = render (mode, interaction, 2);
            double worst = 0.0;
            for (size_t i = 0; i < a.size(); ++i)
                worst = std::max ({ worst, (double) std::abs (a[i] - b[i]), (double) std::abs (a[i] - c[i]) });
            check (worst < 1.0e-4, juce::String ("mismo sonido con bloques de 64, 480 y al azar: ") + (mode == 0 ? "Sync" : "Audio")
                                       + ", interacción " + juce::String (interaction), "diferencia máxima " + db (worst));
        }
}

// --- 4. La latencia declarada es la real, también en bypass

void testLatency()
{
    struct Case { const char* name; std::vector<std::pair<const char*, float>> params; };
    const std::vector<Case> cases = {
        { "Sync (sin latencia)", {} },
        { "Audio, anticipación 5 ms", { { "trigger_mode", 2.0f } } },
        { "Audio + Adaptive 100 ms", { { "trigger_mode", 2.0f }, { "interaction", 1.0f } } },
        { "Limitador 3 ms", { { "ceil_mode", 1.0f } } },
        { "Clip con oversampling", { { "ceil_mode", 3.0f }, { "ceil_os", 1.0f } } },
        { "Audio + Adaptive + limitador", { { "trigger_mode", 2.0f }, { "interaction", 1.0f }, { "ceil_mode", 1.0f } } },
    };

    for (double warmup : { 0.0, 1.0 })              // recién preparado (como al empezar un render) y tras un segundo en marcha
    for (double rate : { 44100.0, 96000.0 })
        for (const auto& c : cases)
            for (int bypass = 0; bypass < 2; ++bypass)
            {
                Rig rig (rate, 256);
                for (const auto& [id, value] : c.params)
                    setParam (rig.p, id, value);
                setParam (rig.p, "mix", 0.0f);               // solo la señal seca, que el plugin alinea con la procesada
                for (int s = 0; s < 4; ++s)
                    setParam (rig.p, ("s" + juce::String (s + 1) + "_on").toRawUTF8(), 0.0f);
                pump (200);                                  // el temporizador declara la latencia
                // En una máquina cargada (los Mac compartidos de GitHub) el temporizador puede tardar más: se le da
                // hasta 3 s. Todos los casos menos Sync tienen latencia, así que 0 es que aún no ha llegado.
                for (int waited = 0; c.params.size() > 0 && rig.p.getLatencySamples() == 0 && waited < 3000; waited += 50)
                    pump (50);
                const int declared = rig.p.getLatencySamples();

                rig.impulseOnly = true;
                rig.run (warmup, 256);                       // deja que el audio adopte la latencia nueva
                rig.bypassed = bypass == 1;
                rig.head.samples = 0;
                rig.captured.clear();
                rig.run (1.0, 256);

                size_t at = 0;
                for (size_t i = 0; i < rig.captured.size(); ++i)
                    if (std::abs (rig.captured[i]) > std::abs (rig.captured[at]))
                        at = i;
                const int measured = (int) at - 1000;
                // Con Adaptive el bajo pasa siempre por la red de fase (un pasa-todo): no añade latencia, pero el pico de un
                // impulso sale hasta 3 muestras después (retrasa algo más unas frecuencias que otras). Nunca antes.
                const bool viaPhaseNetwork = std::string (c.name).find ("Adaptive") != std::string::npos;
                const bool inPlace = viaPhaseNetwork ? measured >= declared && measured <= declared + 3 : measured == declared;
                check (inPlace && std::abs (rig.captured[at]) > (viaPhaseNetwork ? 0.3f : 0.5f),
                       juce::String (bypass ? "bypass" : "latencia") + (warmup > 0.0 ? " en marcha" : " recién preparado") + " a "
                           + juce::String (rate, 0) + ": " + c.name,
                       "declarada " + juce::String (declared) + ", medida " + juce::String (measured));
            }
}

// --- 5. Estado

void randomise (ApeScapeProcessor& p, std::mt19937& random, bool keepAuto = true)
{
    std::uniform_real_distribution<float> unit (0.0f, 1.0f);
    for (auto* param : p.getParameters())
    {
        const float value = unit (random);
        param->setValueNotifyingHost (param->isBoolean() ? std::round (value) : value);     // un DAW solo manda 0 o 1 a un interruptor
    }
    if (keepAuto)
        setParam (p, "align_auto", 0.0f);
}

void testState()
{
    std::mt19937 random (99);
    bool sameValues = true, sameSound = true;
    for (int round = 0; round < 10; ++round)
    {
        Rig a (48000.0, 512);
        randomise (a.p, random);
        a.p.setCustomShape (1, ape::Shape ({ { 0.0f, 1.0f, 0.3f }, { 0.31f, 0.12f, -0.4f }, { 0.77f, 0.6f, 0.0f }, { 1.0f, 1.0f, 0.0f } }));
        juce::MemoryBlock data;
        a.p.getStateInformation (data);

        Rig b (48000.0, 512);
        b.p.setStateInformation (data.getData(), (int) data.getSize());
        const auto& pa = a.p.getParameters();
        const auto& pb = b.p.getParameters();
        for (int i = 0; i < pa.size(); ++i)
            if (std::abs (pa[i]->getValue() - pb[i]->getValue()) > 1.0e-6f)
            {
                sameValues = false;
                std::printf ("    distinto: %s %f %f\n", pa[i]->getName (64).toRawUTF8(), pa[i]->getValue(), pb[i]->getValue());
            }

        juce::MemoryBlock again;
        b.p.getStateInformation (again);
        sameValues = sameValues && again == data;

        // Mismo estado, mismo sonido: se prepara de nuevo para partir de cero en los dos.
        a.p.prepareToPlay (48000.0, 512);
        b.p.prepareToPlay (48000.0, 512);
        a.run (1.0, 512);
        b.run (1.0, 512);
        sameSound = sameSound && a.captured == b.captured && a.finite;
    }
    check (sameValues, "estado: guardar y cargar en otra instancia conserva los 72 parámetros (10 estados al azar)");
    check (sameSound, "estado: la instancia cargada suena idéntica, muestra a muestra");

    // Datos corruptos o ajenos: no debe caerse ni cambiar nada.
    Rig rig (48000.0, 512);
    juce::MemoryBlock good;
    rig.p.getStateInformation (good);
    std::vector<char> junk (4096);
    for (auto& byte : junk)
        byte = (char) random();
    rig.p.setStateInformation (junk.data(), (int) junk.size());
    rig.p.setStateInformation (junk.data(), 0);
    rig.p.setStateInformation (good.getData(), (int) good.getSize() / 2);
    juce::MemoryBlock flipped (good);
    for (size_t i = 16; i < flipped.getSize(); i += 37)
        static_cast<char*> (flipped.getData())[i] ^= 0x55;
    rig.p.setStateInformation (flipped.getData(), (int) flipped.getSize());
    rig.run (0.5, 512);
    check (rig.finite && rig.peak < 4.0f, "estado: datos corruptos, vacíos o truncados no rompen nada");

    // Un estado con Auto pulsado no debe disparar un análisis al cargar.
    Rig pressed (48000.0, 512);
    setParam (pressed.p, "align_auto", 1.0f);
    juce::MemoryBlock withAuto;
    pressed.p.getStateInformation (withAuto);
    Rig loaded (48000.0, 512);
    loaded.p.setStateInformation (withAuto.getData(), (int) withAuto.getSize());
    check (loaded.p.parameters.getRawParameterValue ("align_auto")->load() < 0.5f, "estado: Auto nunca se carga pulsado");
}

// --- 6. Parámetros al azar en cada bloque, con notas MIDI, sin reservas de memoria en el hilo de audio

void testFuzz()
{
    std::mt19937 random (2026);
    for (double rate : { 44100.0, 96000.0 })
    {
        Rig rig (rate, 512);
        rig.run (0.2, 512);
        audioAllocations = 0;
        int note = -1;
        for (int b = 0; b < 1500; ++b)
        {
            randomise (rig.p, random, false);
            juce::MidiBuffer midi;
            if (random() % 3 == 0)
            {
                if (note >= 0)
                    midi.addEvent (juce::MidiMessage::noteOff (1, note), (int) (random() % 64));
                note = 36 + (int) (random() % 24);
                midi.addEvent (juce::MidiMessage::noteOn (1, note, (juce::uint8) (1 + random() % 127)), 64 + (int) (random() % 64));
            }
            if (b % 97 == 0)
                rig.head.samples = (juce::int64) (random() % 1000000);       // salto de posición
            rig.block (128 + (int) (random() % 512), &midi);
        }
        check (rig.finite && rig.peak < 64.0f, "1500 bloques con los 72 parámetros al azar a " + juce::String (rate, 0) + " Hz", "pico " + db (rig.peak));
        check (audioAllocations.load() == 0, "sin reservas de memoria (new) en el hilo de audio a " + juce::String (rate, 0) + " Hz",
               juce::String (audioAllocations.load()) + " reservas");
    }
}

// --- 7. Transporte anómalo

void testTransport()
{
    const auto run = [] (const char* name, const std::function<void (Rig&, int)>& mutate)
    {
        for (int mode : { 0, 1, 2 })
        {
            Rig rig (48000.0, 256);
            setParam (rig.p, "trigger_mode", (float) mode);
            for (int b = 0; b < 400; ++b)
            {
                mutate (rig, b);
                rig.block (256);
            }
            check (rig.finite && rig.peak < 4.0f, juce::String ("transporte: ") + name + ", modo " + juce::String (mode), "pico " + db (rig.peak));
        }
    };

    run ("sin información de transporte", [] (Rig& r, int) { r.head.give = false; });
    run ("parado", [] (Rig& r, int) { r.head.playing = false; });
    run ("arranca y para cada 10 bloques", [] (Rig& r, int b) { r.head.playing = (b / 10) % 2 == 0; });
    run ("tempo 0", [] (Rig& r, int) { r.head.bpm = 0.0; });
    run ("tempo negativo", [] (Rig& r, int) { r.head.bpm = -120.0; });
    run ("tempo 999", [] (Rig& r, int) { r.head.bpm = 999.0; });
    run ("tempo que cambia en cada bloque", [] (Rig& r, int b) { r.head.bpm = 60.0 + (b * 37) % 140; });
    run ("bucle de un compás", [] (Rig& r, int b) { if (b % 30 == 0) r.head.samples = 0; });
    run ("posición negativa (precuenta)", [] (Rig& r, int b) { if (b == 0) r.head.ppqOffset = -8.0; });
    run ("posición muy lejana (compás 250000)", [] (Rig& r, int b) { if (b == 0) r.head.ppqOffset = 1.0e6; });
    run ("retrocede en cada bloque", [] (Rig& r, int) { r.head.samples = std::max<juce::int64> (0, r.head.samples - 400); });

    // Con tempo 0 el ciclo disparado no puede quedarse parado en el fondo de la forma: el bajo tiene que volver.
    for (double bpm : { 0.0, -120.0, std::numeric_limits<double>::quiet_NaN() })
    {
        Rig rig (48000.0, 256);
        setParam (rig.p, "trigger_mode", 2.0f);
        rig.head.bpm = bpm;
        rig.run (3.0, 256);
        float late = 0.0f;
        for (size_t i = rig.captured.size() - 24000; i < rig.captured.size(); ++i)
            late = std::max (late, std::abs (rig.captured[i]));
        check (rig.finite && late > 0.3f, "transporte: en modo Audio con tempo " + juce::String (bpm, 0) + " el bajo vuelve tras cada golpe", "pico final " + db (late));
    }
}

// --- 8. Silencio: sin denormales ni CPU disparada, y la salida se apaga

void testSilence()
{
    Rig rig (48000.0, 512);
    setParam (rig.p, "trigger_mode", 2.0f);
    setParam (rig.p, "interaction", 2.0f);
    setParam (rig.p, "mb_on", 1.0f);
    setParam (rig.p, "mono_on", 1.0f);
    setParam (rig.p, "ceil_mode", 1.0f);

    const auto timeBlocks = [&rig] (int blocks)
    {
        const auto start = juce::Time::getHighResolutionTicks();
        for (int b = 0; b < blocks; ++b)
            rig.block (512);
        return juce::Time::highResolutionTicksToSeconds (juce::Time::getHighResolutionTicks() - start) / blocks;
    };

    const double loud = timeBlocks (400);
    std::fill (rig.kick.begin(), rig.kick.end(), 0.0f);
    // Entrada a cero: se sustituye la señal de bajo por silencio procesando en modo impulso tras la muestra 1000.
    rig.impulseOnly = true;
    timeBlocks (1000);                       // la cola se extingue
    rig.captured.clear();
    const double quiet = timeBlocks (400);
    float tail = 0.0f;
    for (float v : rig.captured)
        tail = std::max (tail, std::abs (v));
    check (quiet < loud * 2.0, "silencio: el coste no se dispara (sin denormales)",
           juce::String (loud * 1.0e6, 1) + " us con señal, " + juce::String (quiet * 1.0e6, 1) + " us en silencio por bloque de 512");
    check (tail == 0.0f, "silencio: con entrada a cero la salida queda en cero exacto", "resto " + db (tail));
}

// --- 9. La ventana se abre y se cierra mientras otro hilo procesa audio y los parámetros cambian

void testEditorWhileProcessing()
{
    Rig rig (48000.0, 512);
    std::atomic<bool> stop { false };
    std::thread audio ([&]
    {
        while (! stop.load())
            rig.block (512);
    });

    std::mt19937 random (5);
    for (int round = 0; round < 12; ++round)
    {
        std::unique_ptr<juce::AudioProcessorEditor> editor (rig.p.createEditor());
        editor->setSize (600 + (int) (random() % 1800), 400 + (int) (random() % 1000));
        editor->setVisible (true);
        editor->addToDesktop (0);
        pump (120);
        randomise (rig.p, random);
        pump (120);
        if (round % 3 == 0)
        {
            juce::MemoryBlock data;
            rig.p.getStateInformation (data);
            rig.p.setStateInformation (data.getData(), (int) data.getSize());
            pump (60);
        }
        editor->removeFromDesktop();
        editor.reset();
    }
    stop = true;
    audio.join();
    check (rig.finite && rig.peak < 64.0f, "ventana: 12 aperturas y cierres con audio en marcha y parámetros al azar", "pico " + db (rig.peak));

    // Dos ventanas seguidas con el estado cargado entre medias, y cerrar sin haberla mostrado.
    std::unique_ptr<juce::AudioProcessorEditor> never (rig.p.createEditor());
    never.reset();
    check (true, "ventana: crear y destruir sin mostrar");
}

// --- Presets de fábrica: todos cargan, piden valores válidos, suenan y sobreviven a guardar y cargar

void testFactoryPresets()
{
    const auto& presets = factoryPresets();
    juce::StringArray names;
    int badValues = 0, badSound = 0, badState = 0, silent = 0;

    for (int index = 0; index < (int) presets.size(); ++index)
    {
        const auto& preset = presets[(size_t) index];
        names.addIfNotAlreadyThere (juce::String::fromUTF8 (preset.name));

        Rig rig (48000.0, 256);
        if (! rig.p.loadFactoryPreset (index))
            ++badValues;

        // Cada valor pedido existe y cabe en el rango de su parámetro; lo demás queda en su valor por defecto.
        for (auto* param : rig.p.getParameters())
        {
            auto* ranged = dynamic_cast<juce::RangedAudioParameter*> (param);
            float expected = ranged->convertFrom0to1 (ranged->getDefaultValue());
            for (const auto& [id, value] : preset.values)
                if (ranged->paramID == id)
                    expected = value;
            const float actual = ranged->convertFrom0to1 (ranged->getValue());
            if (std::abs (actual - expected) > 0.011f * std::max (1.0f, std::abs (expected)))
            {
                ++badValues;
                std::printf ("    %s: %s pedido %g, queda %g\n", preset.name, ranged->paramID.toRawUTF8(), (double) expected, (double) actual);
            }
        }
        for (const auto& [id, value] : preset.values)
            if (rig.p.parameters.getParameter (id) == nullptr)
            {
                ++badValues;
                std::printf ("    %s: no existe %s\n", preset.name, id);
            }
        for (const auto& [stage, points] : preset.shapes)
            if (rig.p.getCustomShape (stage).getPoints().size() < 3)
                ++badValues;

        // Suena: con kick en el sidechain y una nota por negra.
        rig.p.prepareToPlay (48000.0, 256);
        juce::int64 nextNote = 0;
        while (rig.head.samples < 96000)
        {
            juce::MidiBuffer midi;
            if (rig.head.samples >= nextNote)
            {
                midi.addEvent (juce::MidiMessage::noteOn (1, 36, (juce::uint8) 100), 0);
                midi.addEvent (juce::MidiMessage::noteOff (1, 36), 200);
                nextNote += 24000;
            }
            rig.block (256, &midi);
        }
        if (! rig.finite || rig.peak > 2.0f)
        {
            ++badSound;
            std::printf ("    %s: pico %s\n", preset.name, db (rig.peak).toRawUTF8());
        }
        if (rig.peak < 0.05f)
        {
            ++silent;
            std::printf ("    %s: no deja pasar nada\n", preset.name);
        }

        // Guardar y cargar en otra instancia: mismo sonido y mismo nombre.
        juce::MemoryBlock data;
        rig.p.getStateInformation (data);
        Rig other (48000.0, 256);
        other.p.setStateInformation (data.getData(), (int) data.getSize());
        rig.p.prepareToPlay (48000.0, 256);
        other.p.prepareToPlay (48000.0, 256);
        rig.head.samples = other.head.samples = 0;
        rig.captured.clear();
        rig.run (1.0, 256);
        other.run (1.0, 256);
        if (rig.captured != other.captured || rig.p.presetName != other.p.presetName)
            ++badState;
    }

    check (names.size() == (int) presets.size(), "presets de fábrica: " + juce::String ((int) presets.size()) + " presets con nombres distintos");
    check (badValues == 0, "presets de fábrica: todos los valores existen y caben en su rango", juce::String (badValues) + " errores");
    check (badSound == 0 && silent == 0, "presets de fábrica: todos suenan, sin picos fuera de lugar");
    check (badState == 0, "presets de fábrica: guardar y cargar da el mismo sonido y el mismo nombre", juce::String (badState) + " distintos");
}

// --- 10. Varias instancias a la vez no comparten nada

void testInstances()
{
    std::vector<std::unique_ptr<Rig>> rigs;
    for (int i = 0; i < 16; ++i)
        rigs.push_back (std::make_unique<Rig> (48000.0, 256));
    for (int i = 1; i < 16; ++i)
        setParam (rigs[(size_t) i]->p, "s1_shape", (float) (i % 12));
    setParam (rigs[15]->p, "s1_shape", 0.0f);

    std::vector<std::thread> threads;
    for (auto& rig : rigs)
        threads.emplace_back ([&rig] { rig->run (2.0, 256); });
    for (auto& thread : threads)
        thread.join();

    bool finite = true;
    for (auto& rig : rigs)
        finite = finite && rig->finite;
    check (finite && rigs[0]->captured == rigs[15]->captured && rigs[0]->captured != rigs[3]->captured,
           "16 instancias en 16 hilos: cada una con su sonido, y dos iguales dan lo mismo");
}
}

int main()
{
    juce::ScopedJuceInitialiser_GUI gui;

    testLayouts();
    testRatesAndBlocks();
    testBlockIndependence();
    testLatency();
    testState();
    testFuzz();
    testTransport();
    testSilence();
    testEditorWhileProcessing();
    testFactoryPresets();
    testInstances();

    std::printf (failures == 0 ? "\nTODO CORRECTO (0 fallos)\n" : "\nFALLOS: %d\n", failures);
    return failures == 0 ? 0 : 1;
}
