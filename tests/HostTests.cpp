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
    double loopStart = 0.0, loopEnd = 0.0;

    juce::Optional<PositionInfo> getPosition() const override
    {
        if (! give)
            return {};
        PositionInfo info;
        info.setBpm (bpm);
        info.setTimeInSamples (samples);
        info.setPpqPosition (ppqOffset + (double) samples / rate * bpm / 60.0);
        info.setIsPlaying (playing);
        if (loopEnd > loopStart)
        {
            info.setIsLooping (true);
            info.setLoopPoints (juce::AudioPlayHead::LoopPoints { loopStart, loopEnd });
        }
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

// --- 12. Kick de Live: los golpes que cuenta MASTER LINK, simulado con sus mismos mensajes
struct Osc
{
    std::string address, types = ",", data;
    static void text (std::string& to, const std::string& t) { to += t; to.append (4 - t.size() % 4, '\0'); }
    void four (juce::uint32 v) { v = juce::ByteOrder::swapIfLittleEndian (v); data.append (reinterpret_cast<const char*> (&v), 4); }
    explicit Osc (std::string a) : address (std::move (a)) { i (1).i (77); }
    Osc& i (int v) { types += 'i'; four ((juce::uint32) v); return *this; }
    Osc& f (float v) { types += 'f'; juce::uint32 u; std::memcpy (&u, &v, 4); four (u); return *this; }
    Osc& s (const std::string& v) { types += 's'; text (data, v); return *this; }
    bool send (masterlink::Receiver& r) const { std::string m; text (m, address); text (m, types); m += data; return r.handle (m.data(), m.size()); }
};

void testLiveKick()
{
    using Hits = std::vector<std::pair<double, int>>;
    using Status = ApeScapeProcessor::LiveKick;
    constexpr double rate = 48000.0, perBeat = 24000.0;      // a 120 bpm
    const int lead = (int) std::lround (ape::Engine::leadMs * 0.001 * rate);
    int revision = 0;

    const auto live = [&] (masterlink::Receiver& r, const Hits& hits, double anchor, double from, double to, const std::string& track)
    {
        ++revision;
        Osc pattern ("/ml/pattern");
        pattern.i (revision).i (1).i ((int) hits.size()).i (0);
        for (const auto& [beat, velocity] : hits)
            pattern.f ((float) beat).i (velocity);
        return Osc ("/ml/key").i (1).i (0).i (2741).s ("mayor").send (r) && pattern.send (r)
            && Osc ("/ml/play").i (1).i (revision).f ((float) anchor).f ((float) from).f ((float) to).s (track).send (r);
    };
    const auto prepare = [] (Rig& rig, bool useLive)
    {
        setParam (rig.p, "trigger_mode", 1.0f);
        setParam (rig.p, "midi_vel", 100.0f);
        setParam (rig.p, "midi_live", useLive ? 1.0f : 0.0f);
    };
    // La referencia: las mismas notas por MIDI, puestas a mano `lead` muestras antes.
    const auto byMidi = [&] (const std::vector<std::pair<juce::int64, int>>& notes, double seconds)
    {
        Rig rig (rate, 512);
        prepare (rig, false);
        while (rig.head.samples < (juce::int64) (seconds * rate))
        {
            juce::MidiBuffer midi;
            for (const auto& [at, velocity] : notes)
                if (at >= rig.head.samples && at < rig.head.samples + 512)
                {
                    midi.addEvent (juce::MidiMessage::noteOn (1, 36, (juce::uint8) velocity), (int) (at - rig.head.samples));
                    midi.addEvent (juce::MidiMessage::noteOff (1, 36), (int) (at - rig.head.samples));
                }
            rig.block (512, &midi);
        }
        return rig.captured;
    };
    const auto difference = [] (const std::vector<float>& a, const std::vector<float>& b)
    {
        double worst = 0.0;
        for (size_t i = 0; i < std::min (a.size(), b.size()); ++i)
            worst = std::max (worst, (double) std::abs (a[i] - b[i]));
        return worst;
    };

    {
        Rig rig (rate, 512);
        check (rig.p.liveKickStatus() == Status::off, "Kick de Live viene apagado");
        prepare (rig, true);
        check (rig.p.liveKickStatus() == Status::noDevice, "sin MASTER LINK, lo dice");
        juce::MidiBuffer note;
        note.addEvent (juce::MidiMessage::noteOn (1, 36, (juce::uint8) 127), 0);
        rig.block (512, &note);
        rig.run (0.5, 512);
        Rig silent (rate, 512);
        prepare (silent, true);
        silent.run (0.5, 512);
        check (difference (rig.captured, silent.captured) > 0.05, "y mientras tanto dispara con las notas que recibe");
    }

    // Un clip de 2 pulsos en bucle que empieza en el pulso 1 de la canción, con golpes de distinta fuerza.
    const Hits hits { { 0.0, 127 }, { 0.75, 60 }, { 1.5, 100 } };
    std::vector<std::pair<juce::int64, int>> expected;
    for (int turn = 0; turn < 5; ++turn)
        for (const auto& [beat, velocity] : hits)
            expected.push_back ({ (juce::int64) ((1.0 + 2.0 * turn + beat) * perBeat) - lead, velocity });
    const auto reference = byMidi (expected, 4.0);
    const auto nothing = byMidi ({}, 4.0);
    check (difference (reference, nothing) > 0.05, "la referencia por MIDI atenúa");
    for (int pattern = 0; pattern < 4; ++pattern)
    {
        Rig rig (rate, 1024);
        prepare (rig, true);
        const bool sent = live (*rig.p.link, hits, 1.0, 0.0, 2.0, "Bombo ñ");
        std::mt19937 random (11);
        while (rig.head.samples < (juce::int64) (4.0 * rate))
        {
            if (rig.head.samples % 48000 < 1024)
                Osc ("/ml/key").i (1).i (0).i (2741).s ("mayor").send (*rig.p.link);
            rig.block (pattern == 0 ? 32 : pattern == 1 ? 512 : pattern == 2 ? 1024 : 1 + (int) (random() % 1000));
        }
        const double d = difference (rig.captured, reference);
        check (sent && d < 0.003, "Kick de Live suena igual que esas notas por MIDI 3 ms antes, bloques " + juce::String (pattern == 0 ? "de 32" : pattern == 1 ? "de 512" : pattern == 2 ? "de 1024" : "al azar"),
               "diferencia máxima " + db (d));
        check (rig.p.getLatencySamples() == 0, "y sin latencia");
        check (rig.p.liveKickStatus() == Status::following && rig.p.liveKickTrack() == juce::String::fromUTF8 ("Bombo ñ"), "y sabe qué pista sigue");
    }

    // Salto adelante con la canción sonando: suena el golpe de donde cae, y ninguno de los que se saltó.
    {
        Rig rig (rate, 512);
        prepare (rig, true);
        live (*rig.p.link, { { 0.0, 127 }, { 1.0, 127 }, { 2.0, 127 }, { 8.0, 127 } }, 0.0, 0.0, 0.0, "Bombo");
        rig.run (0.25, 512);
        const auto before = rig.head.samples;
        rig.head.ppqOffset = 7.0;                    // del pulso 0,5 al 7,5
        rig.run (0.5, 512);
        const auto expectedAfter = byMidi ({ { 0, 127 }, { (juce::int64) (1.0 * perBeat) - lead, 127 } }, 0.75);
        juce::ignoreUnused (before);
        check (difference (rig.captured, expectedAfter) < 0.003, "al saltar en la canción no dispara los golpes que se salta", db (difference (rig.captured, expectedAfter)));
    }

    // Parado no dispara; pista sin elegir, tampoco, y lo dice.
    {
        Rig rig (rate, 512);
        prepare (rig, true);
        live (*rig.p.link, hits, 0.0, 0.0, 2.0, "Bombo");
        rig.head.playing = false;
        rig.run (1.0, 512);
        check (difference (rig.captured, nothing) < 1.0e-4, "con la canción parada no dispara");
        live (*rig.p.link, {}, 0.0, 0.0, 0.0, "");
        rig.head.playing = true;
        rig.run (0.5, 512);
        check (rig.p.liveKickStatus() == Status::noTrack && rig.finite, "sin pista de bombo elegida, lo dice");
    }

    // El patrón cambia y los bloques son de cualquier tamaño: nunca pide más notas de las que caben ni se sale del bloque.
    {
        Rig rig (rate, 4096);
        prepare (rig, true);
        Hits dense;
        for (int i = 0; i < 200; ++i)
            dense.push_back ({ i * 0.005, 100 });
        live (*rig.p.link, dense, 0.0, 0.0, 1.0, "Redoble");
        rig.run (1.0, 4096);
        rig.head.bpm = 400.0;
        rig.run (1.0, 4096);
        check (rig.finite, "un redoble imposible no rompe nada");
    }
}

// --- 13. Cantidad por sección, con un MASTER LINK simulado
void testSections()
{
    constexpr double rate = 48000.0, perBeat = 24000.0;      // a 120 bpm
    using Names = std::vector<std::pair<double, std::string>>;
    int revision = 0;
    const auto list = [&] (masterlink::Receiver& r, int kind, const Names& names)
    {
        Osc m ("/ml/sections");
        m.i (++revision).i (kind).i ((int) names.size()).i (0);
        for (const auto& [beat, name] : names)
            m.f ((float) beat).s (name);
        return m.send (r);
    };
    const auto scene = [] (masterlink::Receiver& r, int index, const std::string& name) { return Osc ("/ml/scene").i (index).s (name).send (r); };
    const auto next = [] (masterlink::Receiver& r, int index, const std::string& name, double beat) { return Osc ("/ml/next").i (index).s (name).f ((float) beat).send (r); };
    const auto id = [] (const char* name) { return SectionId { juce::String::fromUTF8 (name), false, -1 }; };
    const auto shown = [] (ApeScapeProcessor& p)
    {
        juce::StringArray all;
        for (const auto& r : p.getSections().rows)
            all.add (r.id.label() + " " + juce::String (juce::roundToInt (r.amount * 100.0f)) + (r.playing ? "*" : "") + (r.waiting ? "+" : ""));
        return all.joinIntoString (", ");
    };
    const auto reference = [&] (bool ducking, double seconds)
    {
        Rig rig (rate, 512);
        setParam (rig.p, "s1_on", ducking ? 1.0f : 0.0f);
        rig.run (seconds, 512);
        return rig.captured;
    };
    const auto full = reference (true, 8.0), dry = reference (false, 8.0);
    // La cantidad que se oye en cada muestra: cuánto del ducking normal queda. Solo donde el ducking se nota.
    const auto heard = [&] (const std::vector<float>& out, double fromBeat, double toBeat)
    {
        double lo = 9.0, hi = -9.0;
        for (auto i = (size_t) std::max (0.0, fromBeat * perBeat); i < std::min (out.size(), (size_t) (toBeat * perBeat)); ++i)
            if (const double d = (double) full[i] - dry[i]; std::abs (d) > 0.1)
            {
                const double a = ((double) out[i] - dry[i]) / d;
                lo = std::min (lo, a);
                hi = std::max (hi, a);
            }
        return std::pair { lo, hi };
    };
    const auto isAbout = [] (std::pair<double, double> range, double amount) { return std::abs (range.first - amount) < 0.01 && std::abs (range.second - amount) < 0.01; };
    const auto text = [] (std::pair<double, double> r) { return juce::String (100.0 * r.first, 1) + " a " + juce::String (100.0 * r.second, 1) + " %"; };
    const Names song { { 2.0, "Estrofa" }, { 6.0, "Estribillo" }, { 10.0, "estrofa" }, { 14.0, "Final" } };

    // Apagada, o sin MASTER LINK: exactamente lo de siempre.
    {
        Rig rig (rate, 512);
        rig.p.setSectionAmount (id ("Estrofa"), 0.4f, true);
        rig.p.setSectionsOn (true);
        pump (150);
        rig.run (2.0, 512);
        check (std::equal (rig.captured.begin(), rig.captured.end(), full.begin()) && rig.p.getSections().state == Sections::State::noDevice, "secciones sin MASTER LINK: la cantidad normal, muestra a muestra");
        Rig off (rate, 512);
        off.p.setSectionAmount (id ("Estrofa"), 0.4f, true);
        list (*off.p.link, 0, song);
        pump (150);
        off.run (8.0, 512);
        check (off.captured == full, "secciones apagadas: la cantidad normal, muestra a muestra");
    }

    // Con la canción parada, la marcada es la de donde está el cursor, aunque el dibujo de la envolvente siga girando.
    {
        Rig rig (rate, 512);
        rig.p.setSectionsOn (true);
        rig.p.setSectionAmount (id ("Final"), 0.25f, true);
        list (*rig.p.link, 0, { { 0.0, "Estrofa" }, { 2.0, "Final" } });
        rig.head.playing = false;
        for (int i = 0; i < 300; ++i)       // 3 s; Live, parado, repite siempre la misma posición
        {
            rig.block (512);
            rig.head.samples = 0;
        }
        pump (200);
        check (shown (rig.p) == "Estrofa 100*, Final 25", "con la canción parada, la sección marcada es la del cursor", shown (rig.p));
    }

    // Arrangement: cada sección con lo suyo, con cualquier tamaño de bloque.
    std::vector<float> first;
    for (int pattern = 0; pattern < 3; ++pattern)
    {
        Rig rig (rate, 1024);
        rig.p.setSectionsOn (true);
        rig.p.setSectionAmount (id ("ESTROFA"), 0.4f, true);
        rig.p.setSectionAmount (id ("Final"), 0.0f, true);
        const bool sent = list (*rig.p.link, 0, song);
        pump (200);
        const int allocationsBefore = audioAllocations.load();
        std::mt19937 random (5);
        while (rig.head.samples < (juce::int64) (8.0 * rate))
            rig.block (std::min ((int) (8.0 * rate - (double) rig.head.samples), pattern == 0 ? 512 : pattern == 1 ? 37 : 1 + (int) (random() % 1000)));
        if (pattern > 0)
        {
            double worst = 0.0;
            for (size_t i = 0; i < first.size(); ++i)
                worst = std::max (worst, (double) std::abs (first[i] - rig.captured[i]));
            check (worst < 1.0e-4, "secciones: igual con bloques " + juce::String (pattern == 1 ? "de 37" : "al azar"), db (worst));
            continue;
        }
        first = rig.captured;
        const double lead = 0.023 * rate / perBeat;
        const auto a = heard (first, 0.0, 2.0 - lead), b = heard (first, 2.0, 6.0 - lead), c = heard (first, 6.0, 10.0 - lead), d = heard (first, 10.0, 14.0 - lead), e = heard (first, 14.0, 16.0);
        check (sent && isAbout (a, 1.0), "antes del primer localizador, la normal", text (a));
        check (isAbout (b, 0.4), "Estrofa al 40 %, desde su primer golpe", text (b));
        check (isAbout (c, 1.0), "Estribillo al 100 %, desde su primer golpe", text (c));
        check (isAbout (d, 0.4), "la segunda estrofa, aunque cambien las mayúsculas, igual que la primera", text (d));
        check (isAbout (e, 0.0), "Final al 0 %: sin sidechain", text (e));
        check (audioAllocations.load() == allocationsBefore, "secciones: ninguna reserva de memoria en el audio");
        check (rig.p.getLatencySamples() == 0, "secciones: sin latencia");
    }

    // Spectra y RingMod también: una sección al 0 % suena como su Cantidad a cero; al 50 %, como su Cantidad a la mitad.
    for (const auto& [mode, amountId, name] : { std::tuple { 2.0f, "spec_amount", "Spectra" }, std::tuple { 3.0f, "ring_amount", "RingMod" } })
        for (const float part : { 0.0f, 0.5f })
        {
            const auto render = [&] (bool bySection)
            {
                Rig rig (rate, 512);
                setParam (rig.p, "interaction", mode);
                setParam (rig.p, "s1_mix", bySection ? 80.0f : 80.0f * part);
                setParam (rig.p, amountId, bySection ? 60.0f : 60.0f * part);
                if (bySection)
                {
                    rig.p.setSectionsOn (true);
                    rig.p.setSectionAmount (id ("Estrofa"), part, true);
                    list (*rig.p.link, 0, { { 0.0, "Estrofa" } });
                    pump (200);
                }
                rig.run (2.0, 512);
                return rig.captured;
            };
            const auto a = render (true), b = render (false);
            double worst = 0.0;
            for (size_t i = 0; i < a.size(); ++i)
                worst = std::max (worst, (double) std::abs (a[i] - b[i]));
            check (worst < 1.0e-4, juce::String (name) + ": la sección al " + juce::String (juce::roundToInt (part * 100.0f)) + " % equivale a bajar etapas y Cantidad", db (worst));
        }

    // El cambio en sí, en mitad de un ducking a fondo: la ganancia nunca da un salto.
    {
        ape::SectionTable table;
        table.on = true;
        table.count = 2;
        table.beats = { 0.0, 4.0 };
        table.amounts = { 1.0f, 0.0f };
        const double perSample = 1.0 / perBeat;
        const auto follow = [&] (double loopStart, double loopEnd, int delay, double start, int samples)
        {
            ape::SectionDepth depth;
            depth.prepare (rate);
            std::vector<float> out;
            double song_ = start;
            for (int i = 0; i < samples; ++i)
            {
                if (i % 64 == 0)
                    depth.beginBlock ({ &table, loopStart, loopEnd });
                out.push_back (depth.process (song_ - delay * perSample, perSample, true));
                song_ += perSample;
                if (loopEnd > loopStart && song_ >= loopEnd - 1.0e-9)
                    song_ = loopStart;
            }
            return out;
        };
        const auto out = follow (0.0, 0.0, 0, 3.0, 48000);
        double jump = 0.0;
        for (size_t i = 1; i < out.size(); ++i)
            jump = std::max (jump, (double) std::abs (out[i] - out[i - 1]));
        const auto at = [&] (double ms) { return out[(size_t) (perBeat + ms * 0.001 * rate)]; };
        check (jump < 0.0011 && at (-24.0) == 1.0f && at (-2.9) == 0.0f, "el cambio dura 20 ms y acaba 3 ms antes de la sección, sin saltos", "mayor paso " + juce::String (jump, 5));

        // Bucle dentro de una sección, pegado a la siguiente: no se cuela la cantidad de la de después, tampoco con latencia.
        for (const int delay : { 0, 5040 })
        {
            const auto loop = follow (2.0, 4.0, delay, 3.0, 200000);
            check (*std::min_element (loop.begin(), loop.end()) == 1.0f, "un bucle hasta el final de la sección no toma la cantidad de la siguiente, latencia " + juce::String (delay));
        }
        // Bucle que empieza al 100 % y acaba al 0 %: la vuelta al principio ya llega con la cantidad del principio.
        for (const int delay : { 0, 5040 })
        {
            const auto loop = follow (3.0, 5.0, delay, 3.0, 200000);
            const auto wrap = (size_t) (2.0 * perBeat) + (size_t) delay;
            check (loop[wrap] == 1.0f && loop[wrap - 1200] == 0.0f, "al repetir el bucle, el primer golpe ya lleva su cantidad, latencia " + juce::String (delay));
        }
    }

    // Session: entra la escena en su compás aunque Live lo cuente tarde; una anulada no entra.
    {
        Rig rig (rate, 480);
        rig.p.setSectionsOn (true);
        rig.p.setSectionAmount (id ("Estrofa"), 0.4f, true);
        list (*rig.p.link, 0, { { 0.0, "Final" } });
        rig.p.setSectionAmount (id ("Final"), 0.0f, true);
        list (*rig.p.link, 1, { { -1.0, "Estrofa" }, { -1.0, "Estribillo" }, { -1.0, "" } });
        scene (*rig.p.link, 0, "Estrofa");
        pump (200);
        rig.run (1.0, 480);                                    // hasta el pulso 2
        const bool queued = next (*rig.p.link, 1, "Estribillo", 4.0);
        pump (200);
        check (queued && shown (rig.p) == "Final 0, Estrofa 40*, Estribillo 100+", "Session: dice la que suena y la que espera", shown (rig.p));
        rig.run (0.98, 480);                                   // 20 ms antes del compás Live deja de anunciarla
        next (*rig.p.link, -1, "", -1.0);
        pump (200);
        rig.run (0.12, 480);                                   // el audio ya ha entrado y Live aún cuenta la anterior
        scene (*rig.p.link, 1, "Estribillo");
        pump (200);
        rig.run (0.9, 480);                                    // pulso 6
        next (*rig.p.link, 0, "Estrofa", 12.0);
        pump (200);
        next (*rig.p.link, -1, "", -1.0);                      // anulada
        pump (200);
        rig.run (5.0, 480);
        const double lead = 0.023 * rate / perBeat;
        const auto a = heard (rig.captured, 0.0, 4.0 - lead), b = heard (rig.captured, 4.0, 16.0);
        check (isAbout (a, 0.4), "Session: la escena que suena manda sobre los localizadores", text (a));
        check (isAbout (b, 1.0), "Session: la escena lanzada entra en su compás, y una anulada no entra", text (b));
    }

    // Cambiar el nombre, guardar y abrir, presets y A/B.
    {
        Rig rig (rate, 512);
        rig.p.setSectionsOn (true);
        rig.p.setSectionAmount (id ("Estrofa"), 0.4f, true);
        rig.p.setSectionAmount (id ("Final"), 0.7f, true);
        list (*rig.p.link, 0, song);
        pump (200);
        list (*rig.p.link, 0, { { 2.0, "Verso ñ" }, { 6.0, "Estribillo" }, { 10.0, "estrofa" }, { 14.0, "Coda" } });
        pump (200);
        check (shown (rig.p).startsWith ("Verso " + juce::String::fromUTF8 ("ñ") + " 40") && shown (rig.p).endsWith ("Estribillo 100, estrofa 40, Coda 70"), "al cambiar el nombre conserva la cantidad, y la otra con el nombre de antes también", shown (rig.p));
        list (*rig.p.link, 0, { { 0.0, "Intro" }, { 2.0, "Verso ñ" }, { 6.0, "Coda" }, { 10.0, "estrofa" }, { 14.0, "Coda" } });
        pump (200);
        check (shown (rig.p).endsWith ("Coda 70, estrofa 40"), "con un nombre que ya existía, toma la cantidad de ese", shown (rig.p));

        const auto before = shown (rig.p);
        rig.p.loadFactoryPreset (3);
        rig.p.switchAb (1);
        rig.p.resetToDefaults();
        check (shown (rig.p) == before && rig.p.getSections().on, "presets, INIT y A/B no tocan las secciones");
        check (! rig.p.getStateAsXml().contains ("Coda"), "un preset no guarda las secciones");

        juce::MemoryBlock state;
        rig.p.getStateInformation (state);
        const auto otherOwner = std::make_unique<ApeScapeProcessor>();     // es grande: fuera de la pila
        auto& other = *otherOwner;
        other.setStateInformation (state.getData(), (int) state.getSize());
        check (other.getSections().on && shown (other).contains ("Coda 70"), "se guardan y se abren con el proyecto", shown (other));
        juce::MemoryBlock again;
        other.getStateInformation (again);
        const auto thirdOwner = std::make_unique<ApeScapeProcessor>();     // es grande: fuera de la pila
        auto& third = *thirdOwner;                        // el orden de las propiedades solo se asienta tras la primera carga
        third.setStateInformation (again.getData(), (int) again.getSize());
        juce::MemoryBlock last;
        third.getStateInformation (last);
        check (again == last && shown (third) == shown (other), "guardar y abrir otra vez da el mismo proyecto");
        const auto freshOwner = std::make_unique<ApeScapeProcessor>();     // es grande: fuera de la pila
        auto& fresh = *freshOwner;
        juce::MemoryBlock plain;
        fresh.getStateInformation (plain);
        other.setStateInformation (plain.getData(), (int) plain.getSize());
        check (! other.getSections().on && ! juce::String::fromUTF8 ((const char*) plain.getData() + 8, (int) plain.getSize() - 9).contains ("sections="), "un proyecto sin secciones las deja apagadas");
        for (const char* bad : { "x", "{\"on\":true,\"amounts\":[{\"a\":\"hola\"},7],\"locators\":5}", "[]" })
        {
            Sections broken;
            broken.fromString (bad);
            ape::SectionTable table;
            broken.fill (table);
        }
        check (true, "un texto estropeado no rompe nada");
    }

    // Se pierde la señal: a mitad de la canción y al exportar sigue igual; parada, vuelve a la normal.
    {
        Rig rig (rate, 512);
        rig.p.setSectionsOn (true);
        rig.p.setSectionAmount (id ("Estrofa"), 0.4f, true);
        list (*rig.p.link, 0, { { 0.0, "Estrofa" } });
        pump (200);
        rig.run (0.5, 512);
        pump (3400);
        rig.run (0.5, 512);
        check (! rig.p.link->alive() && isAbout (heard (rig.captured, 0.0, 2.0), 0.4), "sin señal a mitad de la canción, sigue igual", text (heard (rig.captured, 0.0, 2.0)));
        rig.p.setNonRealtime (true);
        rig.head.playing = false;
        rig.run (0.1, 512);
        pump (200);
        check (rig.p.getSections().state == Sections::State::ready, "exportando sin señal, valen las últimas");
        rig.p.setNonRealtime (false);
        pump (200);
        check (rig.p.getSections().state == Sections::State::noDevice, "parada y sin señal, vuelve a la normal y lo dice");
    }
}
}

int main (int argc, char* argv[])
{
    juce::ScopedJuceInitialiser_GUI gui;
    if (argc > 1 && (juce::String (argv[1]) == "live" || juce::String (argv[1]) == "secciones"))      // solo esa parte
    {
        if (juce::String (argv[1]) == "live")
            testLiveKick();
        else
            testSections();
        std::printf (failures == 0 ? "\nTODO CORRECTO (0 fallos)\n" : "\nFALLOS: %d\n", failures);
        return failures == 0 ? 0 : 1;
    }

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
    testLiveKick();
    testSections();

    std::printf (failures == 0 ? "\nTODO CORRECTO (0 fallos)\n" : "\nFALLOS: %d\n", failures);
    return failures == 0 ? 0 : 1;
}
