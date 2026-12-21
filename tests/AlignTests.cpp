// Pruebas de la detección de fase y de Auto (Alineación) con el plugin real, por el mismo camino que un DAW:
// kick por el sidechain, bajo por la entrada principal, se pulsa Auto, corre el audio y el temporizador de la
// interfaz, y se mide con un cálculo independiente del plugin si la relación entre kick y bajo ha mejorado.
// Uso: ApeAlignTests.exe [rapido]

#include "../src/plugin/PluginProcessor.h"
#include "TestSignals.h"

#include <juce_audio_formats/juce_audio_formats.h>

#include <complex>
#include <cstdio>
#include <functional>
#include <random>

namespace
{
int failures = 0;
juce::String lastAutoSummary;
ApeScapeProcessor::AutoAlignReport lastAutoReport;
ApeScapeProcessor::LearnReport lastLearnReport;
juce::MemoryBlock lastState;

void check (bool ok, const juce::String& what, const juce::String& detail = {})
{
    std::printf ("[%s] %s  %s\n", ok ? "PASS" : "FAIL", what.toRawUTF8(), detail.toRawUTF8());
    std::fflush (stdout);
    failures += ok ? 0 : 1;
}

void pump (int ms) { juce::MessageManager::getInstance()->runDispatchLoopUntil (ms); }

double headBpm = 120.0;           // tempo del transporte de prueba

struct Head final : juce::AudioPlayHead
{
    double rate = 48000.0;
    juce::int64 samples = 0;
    juce::Optional<PositionInfo> getPosition() const override
    {
        PositionInfo info;
        info.setBpm (headBpm);
        info.setTimeInSamples (samples);
        info.setPpqPosition ((double) samples / rate * headBpm / 60.0);
        info.setIsPlaying (true);
        return info;
    }
};

float param (ApeScapeProcessor& p, const char* id) { return p.parameters.getRawParameterValue (id)->load(); }

void setParam (ApeScapeProcessor& p, const char* id, float value)
{
    auto* parameter = p.parameters.getParameter (id);
    parameter->setValueNotifyingHost (parameter->convertTo0to1 (value));
}

// --- Medida independiente del plugin: coherencia en graves (por debajo de 160 Hz) entre el kick y el bajo durante
// los 150 ms que siguen a cada golpe. +1: suman del todo; -1: se cancelan; 0: no tienen relación estable.
struct LowPass
{
    double b0 = 0, b1 = 0, b2 = 0, a1 = 0, a2 = 0, x1 = 0, x2 = 0, y1 = 0, y2 = 0;
    LowPass (double rate, double hz, double q)
    {
        const double w = 2.0 * 3.141592653589793 * hz / rate, alpha = std::sin (w) / (2.0 * q), c = std::cos (w), a0 = 1.0 + alpha;
        b0 = (1.0 - c) / 2.0 / a0; b1 = (1.0 - c) / a0; b2 = b0; a1 = -2.0 * c / a0; a2 = (1.0 - alpha) / a0;
    }
    double process (double x)
    {
        const double y = b0 * x + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2;
        x2 = x1; x1 = x; y2 = y1; y1 = y;
        return y;
    }
};

std::vector<double> lowBand (const std::vector<float>& x, double rate)
{
    LowPass a (rate, 160.0, 0.5412), b (rate, 160.0, 1.3066);      // Butterworth de 4.º orden
    std::vector<double> y (x.size());
    for (size_t i = 0; i < x.size(); ++i)
        y[i] = b.process (a.process (x[i]));
    return y;
}

double coherence (const std::vector<float>& kick, const std::vector<float>& bass, const std::vector<int>& onsets, int from, int to, double rate)
{
    const auto k = lowBand (kick, rate), b = lowBand (bass, rate);
    double kb = 0, kk = 0, bb = 0;
    const int window = (int) (0.15 * rate);
    for (const int onset : onsets)
        if (onset >= from && onset + window < to && onset + window < (int) k.size())
            for (int i = onset; i < onset + window; ++i)
            {
                kb += k[(size_t) i] * b[(size_t) i];
                kk += k[(size_t) i] * k[(size_t) i];
                bb += b[(size_t) i] * b[(size_t) i];
            }
    return kk * bb > 1.0e-18 ? kb / std::sqrt (kk * bb) : 0.0;
}

// --- Un caso: el plugin con las etapas apagadas (la salida es el bajo alineado), Auto pulsado en `pressAt`.
struct Outcome
{
    bool finished = false;
    float delayMs = 0, phase = 0;
    bool invert = false;
    ApeScapeProcessor::AutoAlignReport result;
    double before = 0, after = 0;      // coherencia medida a la salida del plugin antes de pulsar y después de terminar Auto
};

Outcome runAuto (double rate, int block, const std::vector<float>& kick, const std::vector<float>& bass, const std::vector<int>& onsets,
                 double pressAt, bool sidechainConnected = true, std::function<void (ApeScapeProcessor&)> setup = {}, double measureFrom = -1.0)
{
    // Dos plugins iguales con la misma entrada: en uno se pulsa Auto; el otro no, y es el «antes» sobre los mismos golpes.
    auto owner = std::make_unique<ApeScapeProcessor>(), referenceOwner = std::make_unique<ApeScapeProcessor>();
    auto& p = *owner;
    auto& reference = *referenceOwner;
    Head head;
    head.rate = rate;
    juce::AudioProcessor::BusesLayout layout;
    layout.inputBuses.add (juce::AudioChannelSet::stereo());
    layout.inputBuses.add (sidechainConnected ? juce::AudioChannelSet::stereo() : juce::AudioChannelSet::disabled());
    layout.outputBuses.add (juce::AudioChannelSet::stereo());
    for (auto* q : { &p, &reference })
    {
        q->setBusesLayout (layout);
        q->setPlayHead (&head);
        q->setRateAndBufferSizeDetails (rate, block);
        q->prepareToPlay (rate, block);
        for (int s = 1; s <= 4; ++s)
            setParam (*q, ("s" + juce::String (s) + "_on").toRawUTF8(), 0.0f);
        if (setup)
            setup (*q);
    }
    pump (100);

    Outcome o;
    const int total = (int) kick.size();
    std::vector<float> out ((size_t) total, 0.0f), referenceOut ((size_t) total, 0.0f);
    juce::MidiBuffer midi;
    bool pressed = false;
    int appliedAt = -1;
    const int channels = sidechainConnected ? 4 : 2;
    for (int start = 0; start + block <= total; start += block)
    {
        if (! pressed && start >= (int) (pressAt * rate))
        {
            setParam (p, "align_auto", 1.0f);
            pressed = true;
            pump (80);              // el temporizador ve la pulsación (en un DAW pasa mientras suena)
        }
        juce::AudioBuffer<float> buffer (channels, block);
        for (int i = 0; i < block; ++i)
        {
            buffer.setSample (0, i, bass[(size_t) (start + i)]);
            buffer.setSample (1, i, bass[(size_t) (start + i)]);
            if (sidechainConnected)
            {
                buffer.setSample (2, i, kick[(size_t) (start + i)]);
                buffer.setSample (3, i, kick[(size_t) (start + i)]);
            }
        }
        juce::AudioBuffer<float> copy (buffer);
        p.processBlock (buffer, midi);
        reference.processBlock (copy, midi);
        for (int i = 0; i < block; ++i)
        {
            out[(size_t) (start + i)] = buffer.getSample (0, i);
            referenceOut[(size_t) (start + i)] = copy.getSample (0, i);
        }
        head.samples += block;
        if (pressed && appliedAt < 0)
        {
            pump (3);
            if (param (p, "align_auto") < 0.5f)
                appliedAt = start + block;
        }
    }
    pump (100);
    o.finished = appliedAt >= 0;
    o.delayMs = param (p, "align_delay");
    o.invert = param (p, "align_invert") > 0.5f;
    o.phase = param (p, "align_phase");
    o.result = p.getLastAutoAlign();
    const int settle = appliedAt + (int) (0.2 * rate);
    // Antes y después sobre los mismos golpes: desde que Auto terminó o, si se pide, desde un instante fijo (así varias
    // pasadas se comparan sobre los mismos compases aunque Auto termine en momentos algo distintos).
    const int from = measureFrom >= 0.0 ? (int) (measureFrom * rate) : (appliedAt >= 0 ? settle : (int) (pressAt * rate));
    o.finished = o.finished && (measureFrom < 0.0 || appliedAt <= from);
    o.before = coherence (kick, referenceOut, onsets, from, total, rate);
    o.after = coherence (kick, out, onsets, from, total, rate);
    p.releaseResources();
    reference.releaseResources();
    return o;
}

juce::String describe (const Outcome& o)
{
    return "Delay " + juce::String (o.delayMs, 3) + " ms, " + (o.invert ? "invertido" : "normal") + ", fase " + juce::String (o.phase, 1)
           + juce::String::fromUTF8 ("°, coherencia ") + juce::String (o.before, 3) + juce::String::fromUTF8 (" → ") + juce::String (o.after, 3)
           + (o.finished ? "" : " (Auto no terminó)") + " | " + o.result.summary.replace ("\n", " ");
}

std::vector<float> shifted (const std::vector<float>& x, double samples, float gain)
{
    // Desplazamiento fraccionario exacto por interpolación sinc con ventana (la prueba no usa nada del plugin).
    std::vector<float> y (x.size(), 0.0f);
    const int half = 32;
    for (int n = 0; n < (int) x.size(); ++n)
    {
        const double at = n - samples;
        const int centre = (int) std::floor (at);
        double sum = 0.0;
        for (int k = centre - half + 1; k <= centre + half; ++k)
        {
            if (k < 0 || k >= (int) x.size())
                continue;
            const double t = at - k;
            const double sinc = std::abs (t) < 1.0e-12 ? 1.0 : std::sin (3.141592653589793 * t) / (3.141592653589793 * t);
            const double w = 0.5 + 0.5 * std::cos (3.141592653589793 * t / half);
            sum += x[(size_t) k] * sinc * w;
        }
        y[(size_t) n] = (float) (gain * sum);
    }
    return y;
}

// --- Bajos con melodía y bajos de nota fija: ¿suman kick y bajo tal como suenan (con el ducking de la etapa 1), golpe a
// golpe? Se compara sin nada, con Adaptive (corrección por golpe con anticipación) y con lo que deje Auto.
struct HeardResult { double meanCoherence = 0, worstCoherence = 1, meanGainDb = 0, worstGainDb = 100, oracle = 0, timeInPhase = 0, oracleTimeInPhase = 0; int hits = 0, latency = 0;
                     std::vector<double> perHit, perHitOracle; std::vector<int> perHitOnset; };

std::vector<float> renderPlugin (double rate, const std::vector<float>& kick, const std::vector<float>& bass,
                                 std::function<void (ApeScapeProcessor&)> setup, int& latency, bool pressAuto = false, double pressAt = 1.0,
                                 std::function<void (ApeScapeProcessor&, double)> during = {})
{
    auto owner = std::make_unique<ApeScapeProcessor>();
    auto& p = *owner;
    Head head;
    head.rate = rate;
    juce::AudioProcessor::BusesLayout layout;
    layout.inputBuses.add (juce::AudioChannelSet::stereo());
    layout.inputBuses.add (juce::AudioChannelSet::stereo());
    layout.outputBuses.add (juce::AudioChannelSet::stereo());
    p.setBusesLayout (layout);
    p.setPlayHead (&head);
    p.setRateAndBufferSizeDetails (rate, 512);
    p.prepareToPlay (rate, 512);
    if (setup)
        setup (p);
    pump (300);
    latency = p.getLatencySamples();
    const int total = (int) kick.size(), block = 512;
    std::vector<float> out ((size_t) total, 0.0f);
    juce::MidiBuffer midi;
    bool pressed = false;
    for (int start = 0; start + block <= total; start += block)
    {
        if (pressAuto && ! pressed && start >= (int) (pressAt * rate))
        {
            setParam (p, "align_auto", 1.0f);
            pressed = true;
            pump (80);
        }
        juce::AudioBuffer<float> buffer (4, block);
        for (int i = 0; i < block; ++i)
        {
            buffer.setSample (0, i, bass[(size_t) (start + i)]);
            buffer.setSample (1, i, bass[(size_t) (start + i)]);
            buffer.setSample (2, i, kick[(size_t) (start + i)]);
            buffer.setSample (3, i, kick[(size_t) (start + i)]);
        }
        p.processBlock (buffer, midi);
        for (int i = 0; i < block; ++i)
            out[(size_t) (start + i)] = buffer.getSample (0, i);
        head.samples += block;
        if (during)
            during (p, (double) (start + block) / rate);
        if (pressed || during)
            pump (2);
    }
    // El DAW compensa la latencia: se adelanta la salida lo que el plugin declara.
    std::vector<float> aligned ((size_t) total, 0.0f);
    for (int i = 0; i + latency < total; ++i)
        aligned[(size_t) i] = out[(size_t) (i + latency)];
    lastAutoSummary = p.getLastAutoAlign().summary.replace ("\n", " ");
    lastAutoReport = p.getLastAutoAlign();
    lastLearnReport = p.getLearnReport();
    lastState.reset();
    p.getStateInformation (lastState);
    p.releaseResources();
    return aligned;
}

// Analítica (FFT) de una señal ya filtrada.
std::vector<std::complex<double>> analyticOf (const std::vector<double>& x)
{
    size_t size = 1;
    while (size < x.size()) size <<= 1;
    std::vector<std::complex<double>> a (size);
    for (size_t i = 0; i < x.size(); ++i) a[i] = x[i];
    ape::analysis::fft (a, false);
    for (size_t i = 1; i < size; ++i) a[i] *= (i < size / 2 ? 2.0 : (i == size / 2 ? 1.0 : 0.0));
    ape::analysis::fft (a, true);
    return a;
}

// Por golpe (250 ms): «fase» = coseno medio de la diferencia de fase entre kick y bajo en graves, ponderado por lo que
// suenan los dos a la vez (+1 en fase, -1 en contrafase; no depende de que el ducking quite el bajo al principio).
// «techo» = lo mismo con el mejor giro de fase constante de ese golpe (lo máximo que puede dar una corrección por golpe).
// «ganancia» = cuánto suma kick + bajo respecto a sumar sus energías (dB): el efecto audible.
HeardResult heard (const std::vector<float>& kick, const std::vector<float>& out, const std::vector<int>& onsets, double fromSeconds, double rate)
{
    const auto k = lowBand (kick, rate), o = lowBand (out, rate);
    const auto ka = analyticOf (k), oa = analyticOf (o);
    HeardResult r;
    double phaseSum = 0, gainSum = 0, oracleSum = 0;
    const int window = (int) (0.25 * rate);
    for (const int onset : onsets)
    {
        if (onset < (int) (fromSeconds * rate) || onset + window >= (int) k.size())
            continue;
        double kk = 0, oo = 0, ko = 0, weight = 0;
        std::complex<double> cross;
        for (int i = onset; i < onset + window; ++i)
        {
            kk += k[(size_t) i] * k[(size_t) i];
            oo += o[(size_t) i] * o[(size_t) i];
            ko += k[(size_t) i] * o[(size_t) i];
            cross += ka[(size_t) i] * std::conj (oa[(size_t) i]);
            weight += std::abs (ka[(size_t) i]) * std::abs (oa[(size_t) i]);
        }
        // % del tiempo en fase (diferencia de fase de menos de 90°), ponderado por lo que suenan los dos a la vez; y lo mismo
        // con el mejor giro constante de ese golpe.
        {
            const auto bestTurn = std::abs (cross) > 0.0 ? cross / std::abs (cross) : std::complex<double> (1.0, 0.0);
            double inPhase = 0, inPhaseBest = 0;
            for (int i = onset; i < onset + window; ++i)
            {
                const auto z = ka[(size_t) i] * std::conj (oa[(size_t) i]);
                const double w = std::abs (z);
                inPhase += z.real() > 0.0 ? w : 0.0;
                inPhaseBest += (z * std::conj (bestTurn)).real() > 0.0 ? w : 0.0;
            }
            if (weight > 1.0e-12)
            {
                r.timeInPhase += inPhase / weight;
                r.oracleTimeInPhase += inPhaseBest / weight;
            }
        }
        if (weight < 1.0e-12 || kk * oo < 1.0e-18)
            continue;
        const double phase = cross.real() / weight;
        const double g = 10.0 * std::log10 ((kk + oo + 2.0 * ko) / (kk + oo));
        phaseSum += phase;
        r.perHit.push_back (phase);
        r.perHitOracle.push_back (std::abs (cross) / weight);
        r.perHitOnset.push_back (onset);
        gainSum += g;
        oracleSum += std::abs (cross) / weight;
        r.worstCoherence = std::min (r.worstCoherence, phase);
        r.worstGainDb = std::min (r.worstGainDb, g);
        ++r.hits;
    }
    if (r.hits > 0)
    {
        r.meanCoherence = phaseSum / r.hits;
        r.timeInPhase /= r.hits;
        r.oracleTimeInPhase /= r.hits;
        r.meanGainDb = gainSum / r.hits;
        r.oracle = oracleSum / r.hits;
    }
    return r;
}

// --- Material real (solo si están los archivos en este ordenador): loops de kick y de bajo al mismo tempo, o un
// kick suelto puesto a negras. Mide lo que hace Auto contra lo mejor que se puede conseguir (búsqueda exhaustiva
// de Delay 0..20 ms y polaridad, con la misma medida independiente) y comprueba que es coherente consigo mismo:
// con el bajo invertido o adelantado, el resultado final tiene que ser el mismo.
std::vector<float> loadMono (const juce::File& file, double rate, double seconds)
{
    juce::AudioFormatManager formats;
    formats.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (file));
    if (reader == nullptr)
        return {};
    juce::AudioBuffer<float> raw ((int) reader->numChannels, (int) reader->lengthInSamples);
    reader->read (&raw, 0, (int) reader->lengthInSamples, 0, true, true);
    std::vector<float> mono ((size_t) raw.getNumSamples(), 0.0f);
    for (int c = 0; c < raw.getNumChannels(); ++c)
        for (int i = 0; i < raw.getNumSamples(); ++i)
            mono[(size_t) i] += raw.getSample (c, i) / (float) raw.getNumChannels();
    // A la frecuencia pedida (interpolación lineal: basta para graves).
    const double ratio = reader->sampleRate / rate;
    const int length = (int) (seconds * rate);
    std::vector<float> out ((size_t) length, 0.0f);
    const double loopLength = (double) mono.size();
    for (int i = 0; i < length; ++i)
    {
        const double at = std::fmod (i * ratio, loopLength);
        const int a = (int) at;
        const double f = at - a;
        out[(size_t) i] = (float) (mono[(size_t) a] * (1.0 - f) + mono[(size_t) ((a + 1) % (int) loopLength)] * f);
    }
    return out;
}

std::vector<int> findOnsets (const std::vector<float>& kick, double rate)
{
    // Ataques del kick: misma idea que el plugin (envolvente rápida contra lenta), solo para colocar las ventanas.
    std::vector<int> onsets;
    float fast = 0.0f, slow = 0.0f;
    const float release = (float) std::exp (-1.0 / (0.010 * rate)), coef = (float) (1.0 - std::exp (-1.0 / (0.060 * rate)));
    int since = (int) rate;
    for (int i = 0; i < (int) kick.size(); ++i)
    {
        const float level = std::abs (kick[(size_t) i]), previous = slow;
        fast = std::max (level, fast * release);
        slow += coef * (fast - slow);
        if (++since > (int) (0.1 * rate) && level > 0.003f && fast > 3.0f * previous + 0.002f)
        {
            onsets.push_back (i);
            since = 0;
        }
    }
    return onsets;
}

double bestAchievable (const std::vector<float>& kick, const std::vector<float>& bass, const std::vector<int>& onsets, int from, double rate, double& bestMs)
{
    const auto k = lowBand (kick, rate), b = lowBand (bass, rate);
    const int window = (int) (0.15 * rate), maxLag = (int) (0.020 * rate);
    double best = -2.0;
    for (int d = 0; d <= maxLag; ++d)
    {
        double kb = 0, kk = 0, bb = 0;
        for (const int onset : onsets)
            if (onset >= from + maxLag && onset + window < (int) k.size())
                for (int i = onset; i < onset + window; ++i)
                {
                    kb += k[(size_t) i] * b[(size_t) (i - d)];
                    kk += k[(size_t) i] * k[(size_t) i];
                    bb += b[(size_t) (i - d)] * b[(size_t) (i - d)];
                }
        const double c = kk * bb > 1.0e-18 ? std::abs (kb) / std::sqrt (kk * bb) : 0.0;
        if (c > best)
        {
            best = c;
            bestMs = 1000.0 * d / rate;
        }
    }
    return best;
}

struct RealPair { const char* name; const char* kick; const char* bass; double bpm; bool oneShot; };

const juce::File& spliceFolder()
{
    static const juce::File folder (juce::File::getSpecialLocation (juce::File::userDocumentsDirectory)
                                        .getChildFile ("Ableton/User Library/User Library/Samples/Splice"));
    return folder;
}

const std::vector<RealPair>& realPairs()
{
    static const std::vector<RealPair> pairs = {
        { "bajo eléctrico 120 + kick deep", "AT_Revival_120_Drum_Kick_Loop_Deep.wav", "CPA_TCP_120_electric_bass_blueberry_kiss_Am.wav", 120.0, false },
        { "synth bass 120 + kick gaze", "SPS_TC_120_kick_loop_gaze.wav", "ZEN_HMH_120_bass_synth_loop_puce_Emin.wav", 120.0, false },
        { "bajo house 128 + kick suelto", "SS_MPCS2_kick_punchy_truth.wav", "KSHMR_sok5_128_bass_synth_house_recoil_F#m.wav", 128.0, true },
        { "808 105 + kick suelto", "OS_ATL_kick_subby.wav", "oss_bas2_105_bass_808_basshall_shatta_limitless_em.wav", 105.0, true },
        { "synth bass 125 + kick suelto", "T_TSFM_kick_oneshot_rome.wav", "VOX_KIIMI_125_bass_synth_tech_house_Fmin.wav", 125.0, true },
    };
    return pairs;
}

/** Kick (loop, o golpe suelto repetido a tempo) y bajo (loop) de una pareja real, los dos a -6 dBFS de pico. */
bool loadRealPair (const RealPair& pair, double rate, double seconds, std::vector<float>& kick, std::vector<float>& bassN)
{
    const auto kickFile = spliceFolder().getChildFile (pair.kick), bassFile = spliceFolder().getChildFile (pair.bass);
    if (! kickFile.existsAsFile() || ! bassFile.existsAsFile())
    {
        std::printf ("[----] %s: no están los archivos, se salta\n", juce::String::fromUTF8 (pair.name).toRawUTF8());
        return false;
    }
    kick.clear();
    if (pair.oneShot)
    {
        juce::AudioFormatManager formats;
        formats.registerBasicFormats();
        std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (kickFile));
        const auto shot = loadMono (kickFile, rate, (double) reader->lengthInSamples / reader->sampleRate);
        kick.assign ((size_t) (seconds * rate), 0.0f);
        for (double t = 0.0; t < seconds; t += 60.0 / pair.bpm)
        {
            const int at = (int) std::lround (t * rate);
            for (size_t i = 0; i < shot.size() && at + (int) i < (int) kick.size(); ++i)
                kick[(size_t) at + i] += shot[i];
        }
    }
    else
        kick = loadMono (kickFile, rate, seconds);
    bassN = loadMono (bassFile, rate, seconds);
    // Los dos a -6 dBFS de pico, para que el nivel de los archivos no decida nada.
    const auto normalise = [] (std::vector<float>& x)
    {
        float peak = 0.0f;
        for (const float v : x) peak = std::max (peak, std::abs (v));
        if (peak > 0.0f) for (auto& v : x) v *= 0.5f / peak;
    };
    normalise (kick);
    normalise (bassN);
    return true;
}

void runReal()
{
    const auto& splice = spliceFolder();
    const double rate = 48000.0, seconds = 14.0;
    int tested = 0;
    for (const auto& pair : realPairs())
    {
        std::vector<float> kick, bassN;
        if (! loadRealPair (pair, rate, seconds, kick, bassN))
            continue;
        const auto onsets = findOnsets (kick, rate);
        ++tested;

        std::vector<float> inverted (bassN.size());
        for (size_t i = 0; i < bassN.size(); ++i) inverted[i] = -bassN[i];
        const auto early = shifted (bassN, -2.5 * 0.001 * rate, 1.0f);

        const auto name = juce::String::fromUTF8 (pair.name);
        const auto original = runAuto (rate, 512, kick, bassN, onsets, 1.0, true, {}, 9.5);
        const auto flipped = runAuto (rate, 512, kick, inverted, onsets, 1.0, true, {}, 9.5);
        const auto moved = runAuto (rate, 512, kick, early, onsets, 1.0, true, {}, 9.5);
        double bestMs = 0.0;
        const double best = bestAchievable (kick, bassN, onsets, (int) (4.0 * rate), rate, bestMs);
        const auto line = [] (const Outcome& o) { return describe (o); };
        std::printf ("       %s: %d ataques; lo mejor posible (búsqueda exhaustiva) %.3f con %.2f ms\n", name.toRawUTF8(), (int) onsets.size(), best, bestMs);

        const auto never = [] (const Outcome& o) { return o.after >= o.before - 0.02; };
        // Si Auto no toca nada en las dos variantes porque no hay relación (|coherencia| < 0,2), quedan igual de «sin relación».
        const auto bothDeclined = [] (const Outcome& a, const Outcome& b)
        { return ! a.result.applied && ! b.result.applied && std::abs (a.after) < 0.2 && std::abs (b.after) < 0.2; };
        check (original.finished && never (original), name + juce::String::fromUTF8 (": nunca empeora"), line (original));
        check (flipped.finished && never (flipped) && (std::abs (flipped.after - original.after) < 0.08 || bothDeclined (flipped, original)),
               name + juce::String::fromUTF8 (", bajo invertido: acaba igual de bien que el original"), line (flipped));
        check (moved.finished && never (moved) && (moved.after > original.after - 0.08 || bothDeclined (moved, original)),
               name + juce::String::fromUTF8 (", bajo adelantado 2,5 ms: acaba igual de bien o mejor"), line (moved));
        // Adaptive con el mismo material: lo que suena con él frente a sin él (fase en graves, 250 ms tras cada golpe).
        {
            int latency = 0;
            const auto plainOut = renderPlugin (rate, kick, bassN, {}, latency);
            const auto adaptiveOut = renderPlugin (rate, kick, bassN, [] (ApeScapeProcessor& p) { setParam (p, "interaction", 1.0f); }, latency);
            const auto off = heard (kick, plainOut, onsets, 2.0, rate), on = heard (kick, adaptiveOut, onsets, 2.0, rate);
            // Nunca empeora la media; si hay margen (techo >= 0,3), la mejora; ningún golpe acaba más de 0,15 peor.
            const bool room = off.oracle >= 0.3;
            check (on.meanCoherence >= off.meanCoherence - 0.01 && (! room || on.meanCoherence > off.meanCoherence + 0.05)
                       && on.worstCoherence > off.worstCoherence - 0.15,
                   name + juce::String::fromUTF8 (", Adaptive: no empeora la media, la mejora si hay margen y ningún golpe acaba mucho peor"),
                   juce::String (off.meanCoherence, 2) + juce::String::fromUTF8 (" → ") + juce::String (on.meanCoherence, 2) + " (techo "
                       + juce::String (off.oracle, 2) + ", peor golpe " + juce::String (off.worstCoherence, 2) + juce::String::fromUTF8 (" → ")
                       + juce::String (on.worstCoherence, 2) + ")");
        }
        check (! original.result.applied || (original.after > original.before + 0.03 && original.after > 0.1),
               name + juce::String::fromUTF8 (": si cambia algo, la mejora es real"), line (original));
    }

    // Misma fuente: un kick con su capa de subgrave (el mismo kick filtrado) llegando 3,3 ms antes y en contrafase.
    const auto kickFile = splice.getChildFile ("SS_MPCS2_kick_punchy_truth.wav");
    if (kickFile.existsAsFile())
    {
        juce::AudioFormatManager formats;
        formats.registerBasicFormats();
        std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (kickFile));
        const auto shot = loadMono (kickFile, rate, (double) reader->lengthInSamples / reader->sampleRate);
        std::vector<float> kick ((size_t) (seconds * rate), 0.0f);
        for (double t = 0.0; t < seconds; t += 0.5)
            for (size_t i = 0; i < shot.size() && (int) (t * rate) + (int) i < (int) kick.size(); ++i)
                kick[(size_t) (t * rate) + i] += 0.5f * shot[i];
        LowPass lp (rate, 150.0, 0.7071);
        std::vector<float> sub (kick.size());
        for (size_t i = 0; i < kick.size(); ++i) sub[i] = (float) lp.process (kick[i]);
        const auto layer = shifted (sub, -3.3 * 0.001 * rate, -1.0f);
        const auto o = runAuto (rate, 512, kick, layer, findOnsets (kick, rate), 1.0);
        // El paso bajo de 150 Hz que hace la capa retrasa sus graves ~1,5 ms: en graves llega ~1,8 ms antes, no 3,3.
        check (o.finished && o.result.estimate.timeDefined && o.delayMs > 1.0f && o.delayMs < 3.3f && o.invert && o.after > 0.97,
               juce::String::fromUTF8 ("kick real + su capa de sub (filtrada) 3,3 ms antes y en contrafase: la reconoce, la alinea en graves e invierte"),
               describe (o) + "  lag " + juce::String (o.result.estimate.lagMs, 2) + " ms");
        ++tested;
    }
    std::printf ("       %d casos con material real\n", tested);
}

// Bajos de prueba. "ataque": la fase de la nota empieza de cero en cada golpe; "libre": oscilador que no se reinicia.
std::vector<float> melodyBass (int n, double rate, std::vector<double> notes, bool retrigger, double noteSeconds, double offsetSeconds)
{
    const double twoPi = 2.0 * 3.141592653589793;
    std::vector<float> x ((size_t) n, 0.0f);
    double phase = 0.0;
    for (int i = 0; i < n; ++i)
    {
        const double t = (double) i / rate - offsetSeconds;
        const int index = t < 0 ? 0 : (int) std::floor (t / noteSeconds);
        const double f = notes[(size_t) index % notes.size()];
        const double sinceNote = t < 0 ? t : t - index * noteSeconds;
        if (retrigger)
            phase = twoPi * f * std::max (0.0, sinceNote);
        else
            phase += twoPi * f / rate;
        const double env = retrigger ? std::exp (-std::max (0.0, sinceNote) / 0.6) : 1.0;
        x[(size_t) i] = (float) (0.45 * env * (std::sin (phase) + 0.3 * std::sin (2.0 * phase)));
    }
    return x;
}

// Aprender: 8 compases grabados con el proyecto sonando (de 1 a 17 s) y medida de 18 s en adelante, con lo aprendido;
// comparado con Adaptive sin aprender y con el mejor giro posible por golpe. También: que se guarda con el proyecto y no en
// los presets, que reconoce los golpes, que si el bajo cambia no lo usa (y no empeora), y Adaptive con Ø y con Delay.
void runLearn()
{
    const double rate = 48000.0, seconds = 36.0, from = 18.0;
    const auto k = testsignals::make ("kick", rate, seconds);
    const int n = (int) k.audio.size();
    const auto adaptiveOn = [] (ApeScapeProcessor& p) { setParam (p, "interaction", 1.0f); };
    const auto learnAt = [] (ApeScapeProcessor& p, double t) { if (t >= 1.0 && t < 1.02) p.startLearning (8); };
    // repeats: el bajo suena igual en cada vuelta del bucle (clip de audio, sampler, sinte que reinicia la fase en cada
    // nota). Con un oscilador libre cada nota empieza en otra fase y sus armónicos se mueven el doble que la fundamental:
    // lo aprendido no se repite, la huella lo ve y esos golpes los decide Adaptive como siempre. 55 Hz libre se repite
    // por casualidad (16 s son ciclos enteros).
    struct Case { const char* name; std::vector<float> bass; bool repeats; };
    std::vector<Case> cases = {
        { "misma nota (55 Hz), ataque en cada golpe", melodyBass (n, rate, { 55.0 }, true, 0.5, 0.0), true },
        { "misma nota (55 Hz), oscilador libre", melodyBass (n, rate, { 55.0 }, false, 0.5, 0.0), true },
        { "melodía (55-41-49-65 Hz), una nota por golpe, ataque", melodyBass (n, rate, { 55.0, 41.2, 49.0, 65.4, 55.0, 73.4, 49.0, 41.2 }, true, 0.5, 0.0), true },
        { "melodía (55-41-49-65 Hz), una nota por golpe, oscilador libre", melodyBass (n, rate, { 55.0, 41.2, 49.0, 65.4, 55.0, 73.4, 49.0, 41.2 }, false, 0.5, 0.0), false },
        { "melodía a corcheas, notas a contratiempo", melodyBass (n, rate, { 49.0, 55.0, 61.7, 41.2, 55.0, 46.2, 65.4, 49.0 }, true, 0.25, 0.125), true },
        { "melodía, cada nota 20 ms antes del kick", melodyBass (n, rate, { 55.0, 41.2, 49.0, 65.4 }, true, 0.5, -0.02), true },
    };
    std::printf ("       Fase en graves tal como suena (+1 en fase) y %% del tiempo en fase, de 18 s en adelante\n");
    const bool onlyReal = juce::SystemStats::getEnvironmentVariable ("APE_ONLY_REAL", {}).isNotEmpty();
    for (const auto& c : cases)
    {
        if (onlyReal)
            break;
        int latency = 0;
        const auto name = juce::String::fromUTF8 (c.name);
        const auto plain = renderPlugin (rate, k.audio, c.bass, {}, latency);
        const auto off = heard (k.audio, plain, k.onsets, from, rate);
        const auto live = heard (k.audio, renderPlugin (rate, k.audio, c.bass, adaptiveOn, latency), k.onsets, from, rate);
        const auto learnedOut = renderPlugin (rate, k.audio, c.bass, adaptiveOn, latency, false, 1.0, learnAt);
        const auto learnReport = lastLearnReport;
        const auto withLearn = heard (k.audio, learnedOut, k.onsets, from, rate);
        std::printf ("       %-62s sin nada %+.2f (%2.0f %%) | Adaptive %+.2f (%2.0f %%, peor %+.2f) | Aprendido %+.2f (%2.0f %%, peor %+.2f) | máximo %.2f (%2.0f %%) | %s\n",
                     name.toRawUTF8(), off.meanCoherence, 100 * off.timeInPhase, live.meanCoherence, 100 * live.timeInPhase, live.worstCoherence,
                     withLearn.meanCoherence, 100 * withLearn.timeInPhase, withLearn.worstCoherence, off.oracle, 100 * off.oracleTimeInPhase,
                     learnReport.summary.toRawUTF8());
        check (learnReport.hasTable && learnReport.bars == 8 && learnReport.hits >= 30 && (! c.repeats || (learnReport.used >= 30 && learnReport.missed <= 2)),
               name + (c.repeats ? juce::String::fromUTF8 (": aprende los 8 compases y reconoce los golpes al reproducir")
                                 : juce::String::fromUTF8 (": aprende los 8 compases (los golpes que no se repiten no los reconoce)")),
               learnReport.summary + " (golpes " + juce::String (learnReport.hits) + ", reconocidos " + juce::String (learnReport.used)
                   + ", no " + juce::String (learnReport.missed) + ")");
        check (withLearn.meanCoherence >= live.meanCoherence - 0.01 && withLearn.worstCoherence >= live.worstCoherence - 0.05
                   && (! c.repeats || withLearn.meanCoherence > 0.75 * off.oracle),
               name + (c.repeats ? juce::String::fromUTF8 (": con lo aprendido, no peor que Adaptive y cerca del máximo posible (75 %)")
                                 : juce::String::fromUTF8 (": con lo aprendido, no peor que Adaptive")),
               juce::String (live.meanCoherence, 2) + juce::String::fromUTF8 (" → ") + juce::String (withLearn.meanCoherence, 2) + " (máximo "
                   + juce::String (off.oracle, 2) + ")");
    }

    // Material real: loops de Splice (un clip de audio suena igual en cada vuelta), cada pareja a su tempo.
    for (const auto& pair : realPairs())
    {
        if (onlyReal && ! juce::String::fromUTF8 (pair.name).contains (juce::SystemStats::getEnvironmentVariable ("APE_ONLY_REAL", {})))
            continue;
        const double loopSeconds = 32.0 * 60.0 / pair.bpm, total = 1.0 + 2.0 * loopSeconds + 2.0, measureFrom = 2.0 + loopSeconds;
        std::vector<float> kick, bass;
        if (! loadRealPair (pair, rate, total, kick, bass))
            continue;
        headBpm = pair.bpm;
        const auto onsets = findOnsets (kick, rate);
        int latency = 0;
        const auto name = juce::String::fromUTF8 (pair.name);
        const auto off = heard (kick, renderPlugin (rate, kick, bass, {}, latency), onsets, measureFrom, rate);
        const auto live = heard (kick, renderPlugin (rate, kick, bass, adaptiveOn, latency), onsets, measureFrom, rate);
        const auto withLearn = heard (kick, renderPlugin (rate, kick, bass, adaptiveOn, latency, false, 1.0, learnAt), onsets, measureFrom, rate);
        const auto report = lastLearnReport;
        headBpm = 120.0;
        if (juce::SystemStats::getEnvironmentVariable ("APE_HITS", {}).isNotEmpty())
            for (size_t h = 0; h < withLearn.perHit.size() && h < live.perHit.size(); ++h)
                std::printf ("         golpe %5.2f s  beat %5.2f  Adaptive %+.2f  Aprendido %+.2f  máximo %.2f%s\n", withLearn.perHitOnset[h] / rate,
                             std::fmod (withLearn.perHitOnset[h] / rate * pair.bpm / 60.0, 32.0), live.perHit[h], withLearn.perHit[h], off.perHitOracle[h],
                             withLearn.perHit[h] < live.perHit[h] - 0.1 ? "   <--" : "");
        std::printf ("       %-32s sin nada %+.2f (%2.0f %%) | Adaptive %+.2f (%2.0f %%, peor %+.2f) | Aprendido %+.2f (%2.0f %%, peor %+.2f) | máximo %.2f (%2.0f %%) | %s\n",
                     name.toRawUTF8(), off.meanCoherence, 100 * off.timeInPhase, live.meanCoherence, 100 * live.timeInPhase, live.worstCoherence,
                     withLearn.meanCoherence, 100 * withLearn.timeInPhase, withLearn.worstCoherence, off.oracle, 100 * off.oracleTimeInPhase,
                     report.summary.toRawUTF8());
        check (report.hasTable && withLearn.meanCoherence >= live.meanCoherence - 0.02 && withLearn.worstCoherence >= live.worstCoherence - 0.1,
               name + juce::String::fromUTF8 (" (material real): aprende y con lo aprendido no queda peor que Adaptive"),
               juce::String (live.meanCoherence, 2) + juce::String::fromUTF8 (" → ") + juce::String (withLearn.meanCoherence, 2) + " (máximo "
                   + juce::String (off.oracle, 2) + ") " + report.summary);
    }

    if (onlyReal)
        return;

    // Lo aprendido se guarda con el proyecto (y vuelve al abrirlo), pero no va en los presets.
    {
        int latency = 0;
        const auto bass = melodyBass (n, rate, { 55.0, 41.2, 49.0, 65.4 }, true, 0.5, 0.0);
        renderPlugin (rate, k.audio, bass, adaptiveOn, latency, false, 1.0, learnAt);
        const auto saved = lastState;
        auto reopened = std::make_unique<ApeScapeProcessor>();
        reopened->setStateInformation (saved.getData(), (int) saved.getSize());
        const auto& table = reopened->getLearnedTable();
        check (table.count >= 30 && table.bars == 8 && reopened->getLearnReport().hasTable,
               juce::String::fromUTF8 ("Aprender: se guarda con el proyecto y vuelve al abrirlo"), juce::String (table.count) + " golpes");
        check (! reopened->getStateAsXml().contains ("learned"), juce::String::fromUTF8 ("Aprender: no va en los presets ni en A/B"));
    }

    // Si el bajo ya no es el aprendido (otra melodía), no se usa lo aprendido y no empeora respecto a Adaptive.
    {
        int latency = 0;
        auto bass = melodyBass (n, rate, { 55.0, 41.2, 49.0, 65.4 }, true, 0.5, 0.0);
        const auto other = melodyBass (n, rate, { 73.4, 61.7, 46.2, 82.4 }, true, 0.5, 0.0);
        for (int i = (int) (17.5 * rate); i < n; ++i)
            bass[(size_t) i] = other[(size_t) i];
        const auto live = heard (k.audio, renderPlugin (rate, k.audio, bass, adaptiveOn, latency), k.onsets, from, rate);
        const auto learnedOut = renderPlugin (rate, k.audio, bass, adaptiveOn, latency, false, 1.0, learnAt);
        const auto report = lastLearnReport;
        const auto withLearn = heard (k.audio, learnedOut, k.onsets, from, rate);
        check (report.missed >= 28 && withLearn.meanCoherence > live.meanCoherence - 0.03,
               juce::String::fromUTF8 ("Aprender: si el bajo cambia de melodía, no reconoce esos golpes y queda como Adaptive"),
               juce::String::fromUTF8 ("reconocidos ") + juce::String (report.used) + ", no " + juce::String (report.missed) + "; "
                   + juce::String (live.meanCoherence, 2) + " vs " + juce::String (withLearn.meanCoherence, 2));
    }

    // Adaptive con Ø y con Delay puestos: elige el giro para el bajo tal como suena (antes no los tenía en cuenta).
    {
        int latency = 0;
        const auto bass = melodyBass (n, rate, { 55.0, 41.2, 49.0, 65.4, 55.0, 73.4, 49.0, 41.2 }, true, 0.5, 0.0);
        const auto base = heard (k.audio, renderPlugin (rate, k.audio, bass, adaptiveOn, latency), k.onsets, 2.0, rate);
        const auto inverted = heard (k.audio, renderPlugin (rate, k.audio, bass, [] (ApeScapeProcessor& p) { setParam (p, "interaction", 1.0f); setParam (p, "align_invert", 1.0f); }, latency),
                                     k.onsets, 2.0, rate);
        const auto delayed = heard (k.audio, renderPlugin (rate, k.audio, bass, [] (ApeScapeProcessor& p) { setParam (p, "interaction", 1.0f); setParam (p, "align_delay", 4.0f); }, latency),
                                    k.onsets, 2.0, rate);
        check (inverted.meanCoherence > base.meanCoherence - 0.03 && delayed.meanCoherence > base.meanCoherence - 0.05,
               juce::String::fromUTF8 ("Adaptive con Ø y con 4 ms de Delay: sigue poniendo en fase cada golpe"),
               juce::String::fromUTF8 ("sin nada ") + juce::String (base.meanCoherence, 2) + juce::String::fromUTF8 (", con Ø ") + juce::String (inverted.meanCoherence, 2)
                   + ", con Delay " + juce::String (delayed.meanCoherence, 2));
    }
}

// --- Prototipo de «phase lock» (solo en el banco de pruebas): mientras suena el kick, la banda de subgrave del bajo
// sigue la fase del kick (es decir, cambia de frecuencia hasta la del kick) y al acabar el golpe se queda con el giro que
// tenga. Fuera de los golpes no cambia nada. Se mide lo que suena y cuánto se desvía el tono del subgrave.
// Uso: ApeAlignTests.exe fase. Por defecto, analíticas con 25 ms de anticipación (lo que Adaptive ya tiene de latencia).
// APE_LOOKAHEAD_MS=0: ideal (FFT del archivo entero). APE_CAUSAL=1: sin anticipación (red de fase del plugin y filtros
// causales). Otros: APE_SUB_HZ, APE_TRACK_MS, APE_RELEASE, APE_PRE_MS, APE_KICK_HZ, APE_KICK_ORDER, APE_WAV_DIR (escribe WAV).
std::vector<std::complex<double>> analyticBand (const std::vector<float>& x, double rate, double hz)
{
    size_t size = 1;
    while (size < x.size() + (size_t) rate) size <<= 1;
    std::vector<std::complex<double>> a (size);
    for (size_t i = 0; i < x.size(); ++i) a[i] = x[i];
    ape::analysis::fft (a, false);
    const double pi = 3.141592653589793;
    for (size_t i = 0; i < size; ++i)
    {
        const double f = (double) i * rate / (double) size;
        double g = i == 0 ? 1.0 : (i < size / 2 ? 2.0 : 0.0);
        if (f > hz)
            g *= f >= 1.3 * hz ? 0.0 : 0.5 + 0.5 * std::cos (pi * (f - hz) / (0.3 * hz));
        a[i] *= g;
    }
    ape::analysis::fft (a, true);
    a.resize (x.size());
    return a;
}

// Analítica de la banda [lo, hi] con un filtro simétrico de ±lookahead (ventana de Hann): lo que se puede calcular en tiempo
// real con esa latencia, sin error de fase.
std::vector<std::complex<double>> analyticFir (const std::vector<float>& x, double rate, double lo, double hi, double lookaheadMs)
{
    const double pi = 3.141592653589793;
    const int L = (int) (lookaheadMs * 0.001 * rate);
    size_t size = 1;
    while (size < x.size() + (size_t) (2 * L + 1)) size <<= 1;
    std::vector<std::complex<double>> a (size), h (size);
    for (size_t i = 0; i < x.size(); ++i) a[i] = x[i];
    for (int m = -L; m <= L; ++m)
    {
        const double w = 0.5 + 0.5 * std::cos (pi * m / (L + 1.0));
        const std::complex<double> v = m == 0 ? std::complex<double> (2.0 * (hi - lo) / rate, 0.0)
                                              : (std::polar (1.0, 2.0 * pi * hi * m / rate) - std::polar (1.0, 2.0 * pi * lo * m / rate))
                                                    / std::complex<double> (0.0, pi * m);
        h[(size_t) ((m + (int) size) % (int) size)] = w * v;
    }
    ape::analysis::fft (a, false);
    ape::analysis::fft (h, false);
    for (size_t i = 0; i < size; ++i) a[i] *= h[i];
    ape::analysis::fft (a, true);
    a.resize (x.size());
    return a;
}

struct LockSettings
{
    double maxSemis = 100.0;     // desvío de tono máximo del subgrave (semitonos); muy grande = sin límite
    double subHz = 100.0;        // banda que se engancha
    double trackMs = 1.0;        // rapidez con que sigue la fase del kick
    double releaseLevel = 0.1;   // el golpe acaba cuando el kick (en graves) baja de esta fracción de su pico
    double preMs = 20.0;         // antes del golpe, gira el subgrave hasta la fase de arranque (como Adaptive)
    double kickHz = 160.0;       // paso bajo del kick para leer su fase (tiempo real)
    bool kickFourth = false;     // 4.º orden (si no, 2.º: menos retardo que corregir; mide mejor)
    double lookaheadMs = 0.0;    // > 0: analíticas con un filtro simétrico de esta anticipación (latencia)
    bool causal = false;         // analítica con la red de fase del plugin y sin mirar el futuro (salvo el arranque)
};

struct LockStats { double meanSemis = 0, p95Semis = 0, over1 = 0, over3 = 0; };

std::vector<float> phaseLock (const std::vector<float>& out, const std::vector<float>& kick, const std::vector<int>& onsets, double rate,
                              const LockSettings& s, LockStats& stats, double fromSeconds)
{
    const int n = (int) out.size();
    const double pi = 3.141592653589793, twoPi = 2.0 * pi;
    std::vector<std::complex<double>> K, S;
    std::vector<float> sub ((size_t) n);
    if (! s.causal)
    {
        K = analyticBand (kick, rate, 160.0);
        S = analyticBand (out, rate, s.subHz);
        for (int i = 0; i < n; ++i) sub[(size_t) i] = (float) S[(size_t) i].real();
    }
    std::vector<float> whole = out;
    if (s.causal)
    {
        // Lo que podría hacer el plugin en tiempo real: subgrave con un paso bajo, analíticas con la red de fase del plugin
        // (I - jQ: con su convenio, Q va 90° por delante). Todo el bajo sale por la rama I (como ya hace con Adaptive) y el
        // subgrave se cambia por su versión girada. La fase del kick se corrige con lo que la red y el paso bajo le añaden a
        // su frecuencia instantánea.
        LowPass ka (rate, s.kickHz, s.kickFourth ? 0.5412 : 0.7071), kb (rate, s.kickHz, 1.3066), sa (rate, s.subHz, 0.5412), sb (rate, s.subHz, 1.3066);
        const auto kickFilter = [&] (double x) { const double a = ka.process (x); return s.kickFourth ? kb.process (a) : a; };
        ape::HilbertNetwork kn, sn, wn;
        kn.prepare (rate);
        sn.prepare (rate);
        wn.prepare (rate);
        std::vector<double> chainI;
        {
            const double lo = std::tan (pi * 0.7 / rate), hi = std::tan (pi * 0.498);
            const double ratio = std::pow (hi / lo, 1.0 / 19.0);
            for (int j = 0; j < 20; j += 2)
            {
                const double t = lo * std::pow (ratio, (double) j);
                chainI.push_back ((t - 1.0) / (t + 1.0));
            }
        }
        const auto kickPath = [&] (double hz)
        {
            const auto z1 = std::polar (1.0, -twoPi * hz / rate), z2 = z1 * z1;
            std::complex<double> h (1.0, 0.0);
            for (const double c : chainI) h *= (c + z1) / (1.0 + c * z1);
            for (const auto* f : { &ka, &kb })
                if (f == &ka || s.kickFourth)
                    h *= (f->b0 + f->b1 * z1 + f->b2 * z2) / (1.0 + f->a1 * z1 + f->a2 * z2);
            return h;
        };
        K.resize ((size_t) n);
        S.resize ((size_t) n);
        double kickHz = 60.0;
        std::complex<double> previousRaw;
        for (int i = 0; i < n; ++i)
        {
            double ki = 0, kq = 0, si = 0, sq = 0, wi = 0, wq = 0;
            kn.process (kickFilter (kick[(size_t) i]), ki, kq);
            sn.process (sb.process (sa.process (out[(size_t) i])), si, sq);
            wn.process (out[(size_t) i], wi, wq);
            const std::complex<double> raw (ki, -kq);
            // frecuencia instantánea del kick (con la fase sin corregir: la corrección cambia despacio)
            if (std::abs (raw) > 1.0e-9 && std::abs (previousRaw) > 1.0e-9)
            {
                const double f = std::arg (raw * std::conj (previousRaw)) * rate / twoPi;
                kickHz += (std::clamp (f, 20.0, 300.0) - kickHz) * (1.0 - std::exp (-1.0 / (0.002 * rate)));
            }
            previousRaw = raw;
            const auto path = kickPath (kickHz);
            K[(size_t) i] = raw * std::conj (path) / std::max (1.0e-12, std::abs (path));
            S[(size_t) i] = { si, -sq };
            sub[(size_t) i] = (float) si;
            whole[(size_t) i] = (float) wi;
        }
    }
    else if (s.lookaheadMs > 0.0)
    {
        K = analyticFir (kick, rate, 20.0, 160.0, s.lookaheadMs);
        S = analyticFir (out, rate, 20.0, s.subHz, s.lookaheadMs);
        for (int i = 0; i < n; ++i) sub[(size_t) i] = (float) S[(size_t) i].real();
    }
    else
    {
        K = analyticBand (kick, rate, 160.0);
        S = analyticBand (out, rate, s.subHz);
        for (int i = 0; i < n; ++i) sub[(size_t) i] = (float) S[(size_t) i].real();
    }

    // Ventanas: [golpe - pre, golpe) gira hasta el giro de arranque; [golpe, fin del golpe) sigue la fase del kick.
    std::vector<int> windowEnd ((size_t) n, -1), preOf ((size_t) n, -1);
    const int pre = (int) (s.preMs * 0.001 * rate);
    for (size_t h = 0; h < onsets.size(); ++h)
    {
        const int onset = onsets[h], limit = std::min (n, h + 1 < onsets.size() ? onsets[h + 1] - pre : onset + (int) (0.4 * rate));
        double peak = 0;
        for (int i = onset; i < std::min (limit, onset + (int) (0.05 * rate)); ++i) peak = std::max (peak, std::abs (K[(size_t) i]));
        int end = onset + (int) (0.005 * rate);
        while (end < limit && std::abs (K[(size_t) end]) > s.releaseLevel * peak) ++end;
        for (int i = onset; i < end; ++i) windowEnd[(size_t) i] = end;
        for (int i = std::max (0, onset - pre); i < onset; ++i) preOf[(size_t) i] = onset;
    }

    const double alpha = 1.0 - std::exp (-1.0 / (s.trackMs * 0.001 * rate));
    double theta = 0.0, bassHz = 50.0;
    std::vector<float> y ((size_t) n);
    std::vector<std::pair<double, double>> deviations;      // (semitonos, peso)
    double weightSum = 0, semisSum = 0;
    for (int i = 0; i < n; ++i)
    {
        if (i > 0 && std::abs (S[(size_t) i]) > 1.0e-9 && std::abs (S[(size_t) i - 1]) > 1.0e-9)
        {
            const double f = std::arg (S[(size_t) i] * std::conj (S[(size_t) i - 1])) * rate / twoPi;
            bassHz += (std::clamp (f, 25.0, 200.0) - bassHz) * (1.0 - std::exp (-1.0 / (0.01 * rate)));
        }
        const double maxStep = twoPi * bassHz * (std::pow (2.0, s.maxSemis / 12.0) - 1.0) / rate;
        double step = 0.0;
        if (windowEnd[(size_t) i] >= 0)
        {
            const double target = std::arg (K[(size_t) i]) - std::arg (S[(size_t) i]);
            step = alpha * std::remainder (target - theta, twoPi);
        }
        else if (preOf[(size_t) i] >= 0)
        {
            // Sin futuro en tiempo real tampoco: el plugin ya ve el kick antes de que suene el bajo (en modo Audio) y Adaptive lo
            // predice; aquí se usa la fase 3 ms después del ataque.
            const int at = std::min (n - 1, preOf[(size_t) i] + (int) (0.003 * rate));
            const double target = std::arg (K[(size_t) at]) - std::arg (S[(size_t) at]);
            const int left = preOf[(size_t) i] - i;
            step = std::remainder (target - theta, twoPi) / (double) left;
        }
        step = std::clamp (step, -maxStep, maxStep);
        theta = std::remainder (theta + step, twoPi);
        const auto rotated = S[(size_t) i] * std::polar (1.0, theta);
        y[(size_t) i] = (float) (whole[(size_t) i] - sub[(size_t) i] + rotated.real());
        if (i >= (int) (fromSeconds * rate))
        {
            const double hz = step * rate / twoPi;
            const double semis = std::abs (12.0 * std::log2 (std::max (1.0, bassHz + hz) / bassHz));
            const double w = std::abs (S[(size_t) i]);
            deviations.push_back ({ semis, w });
            weightSum += w;
            semisSum += w * semis;
        }
    }
    if (weightSum > 0)
    {
        stats.meanSemis = semisSum / weightSum;
        std::sort (deviations.begin(), deviations.end());
        double acc = 0;
        for (const auto& [semis, w] : deviations)
        {
            acc += w;
            if (semis > 1.0) stats.over1 += w;
            if (semis > 3.0) stats.over3 += w;
            if (acc >= 0.95 * weightSum && stats.p95Semis == 0.0) stats.p95Semis = semis;
        }
        stats.over1 /= weightSum;
        stats.over3 /= weightSum;
    }
    return y;
}

// Desvío de tono que el plugin le pone al subgrave: la diferencia de fase entre el subgrave de `out` y el de `reference` (el
// mismo bajo con otro giro, con el mismo ducking) es el giro aplicado; su derivada es el cambio de frecuencia. En semitonos sobre
// la nota del bajo (suavizada 20 ms), ponderado por lo que suena en `out`.
LockStats pitchDeviation (const std::vector<float>& reference, const std::vector<float>& out, double rate, double fromSeconds)
{
    const auto a = analyticBand (reference, rate, 100.0), b = analyticBand (out, rate, 100.0);
    const double twoPi = 2.0 * 3.141592653589793, fast = 1.0 - std::exp (-1.0 / (0.002 * rate)), slow = 1.0 - std::exp (-1.0 / (0.02 * rate));
    double note = 50.0, shift = 0.0, weightSum = 0.0, sum = 0.0, top = 0.0;
    for (const auto& v : a) top = std::max (top, std::abs (v));
    std::vector<std::pair<double, double>> all;
    for (size_t i = 1; i < a.size(); ++i)
    {
        const bool audible = std::abs (a[i]) > 1.0e-3 * top && std::abs (a[i - 1]) > 1.0e-3 * top;
        if (audible)
        {
            note += (std::clamp (std::arg (a[i] * std::conj (a[i - 1])) * rate / twoPi, 15.0, 400.0) - note) * slow;
            const auto turn = (b[i] * std::conj (a[i])) * std::conj (b[i - 1] * std::conj (a[i - 1]));
            shift += (std::arg (turn) * rate / twoPi - shift) * fast;
        }
        if ((double) i < fromSeconds * rate || ! audible)
            continue;
        const double semis = std::abs (12.0 * std::log2 (std::max (1.0, note + shift) / note)), w = std::abs (b[i]);
        all.push_back ({ semis, w });
        weightSum += w;
        sum += w * semis;
    }
    LockStats st;
    if (weightSum <= 0.0)
        return st;
    st.meanSemis = sum / weightSum;
    std::sort (all.begin(), all.end());
    double acc = 0.0;
    for (const auto& [semis, w] : all)
    {
        acc += w;
        if (semis > 1.0) st.over1 += w;
        if (semis > 3.0) st.over3 += w;
        if (acc >= 0.95 * weightSum && st.p95Semis == 0.0) st.p95Semis = semis;
    }
    st.over1 /= weightSum;
    st.over3 /= weightSum;
    return st;
}

void runPhaseLock()
{
    const double rate = 48000.0, seconds = 12.0, from = 2.0;
    const auto k = testsignals::make ("kick", rate, seconds);
    const int n = (int) k.audio.size();
    const auto adaptiveOn = [] (ApeScapeProcessor& p) { setParam (p, "interaction", 1.0f); };
    struct Case { juce::String name; std::vector<float> kick, bass; std::vector<int> onsets; double from; bool synthetic = true; };
    struct Result { juce::String name; bool synthetic; double adaptive, lock, adaptiveWorst, lockWorst; float zeroDifference; };
    std::vector<Result> results;
    std::vector<Case> cases = {
        { "misma nota (55 Hz), ataque", k.audio, melodyBass (n, rate, { 55.0 }, true, 0.5, 0.0), k.onsets, from },
        { juce::String::fromUTF8 ("melodía 55-41-49-65, ataque"), k.audio, melodyBass (n, rate, { 55.0, 41.2, 49.0, 65.4, 55.0, 73.4, 49.0, 41.2 }, true, 0.5, 0.0), k.onsets, from },
        { juce::String::fromUTF8 ("melodía, oscilador libre"), k.audio, melodyBass (n, rate, { 55.0, 41.2, 49.0, 65.4, 55.0, 73.4, 49.0, 41.2 }, false, 0.5, 0.0), k.onsets, from },
        { juce::String::fromUTF8 ("melodía a corcheas"), k.audio, melodyBass (n, rate, { 49.0, 55.0, 61.7, 41.2, 55.0, 46.2, 65.4, 49.0 }, true, 0.25, 0.125), k.onsets, from },
    };
    for (const auto& pair : realPairs())
    {
        Case c { juce::String::fromUTF8 (pair.name), {}, {}, {}, from, false };
        if (! loadRealPair (pair, rate, seconds, c.kick, c.bass))
            continue;
        c.onsets = findOnsets (c.kick, rate);
        cases.push_back (std::move (c));
    }
    const auto env = [] (const char* name, double fallback)
    {
        const auto v = juce::SystemStats::getEnvironmentVariable (name, {});
        return v.isNotEmpty() ? v.getDoubleValue() : fallback;
    };
    LockSettings base;
    base.subHz = env ("APE_SUB_HZ", base.subHz);
    base.trackMs = env ("APE_TRACK_MS", base.trackMs);
    base.releaseLevel = env ("APE_RELEASE", base.releaseLevel);
    base.causal = env ("APE_CAUSAL", 0.0) > 0.5;
    base.preMs = env ("APE_PRE_MS", base.preMs);
    base.kickHz = env ("APE_KICK_HZ", base.kickHz);
    base.kickFourth = env ("APE_KICK_ORDER", 2.0) > 3.0;
    base.lookaheadMs = env ("APE_LOOKAHEAD_MS", 25.0);
    if (base.causal)
        base.preMs = env ("APE_PRE_MS", 0.0);      // sin anticipación no se puede girar antes del golpe
    std::printf ("       Phase lock (%s): subgrave < %.0f Hz, sigue en %.1f ms, golpe hasta %.0f %% del pico. Fase +1 = en fase; %% del tiempo en fase;\n"
                 "       desvío de tono del subgrave ponderado por lo que suena: medio / percentil 95 / %% del tiempo con más de 1 y de 3 semitonos\n",
                 base.causal ? "tiempo real sin anticipación" : (base.lookaheadMs > 0 ? (juce::String ("anticipación ") + juce::String (base.lookaheadMs, 0) + " ms").toRawUTF8() : "ideal"), base.subHz, base.trackMs, 100.0 * base.releaseLevel);
    for (const auto& c : cases)
    {
        int latency = 0;
        const auto plain = renderPlugin (rate, c.kick, c.bass, {}, latency);
        const auto off = heard (c.kick, plain, c.onsets, c.from, rate);
        const auto live = heard (c.kick, renderPlugin (rate, c.kick, c.bass, adaptiveOn, latency), c.onsets, c.from, rate);
        std::printf ("       %s\n         sin nada %+.2f (%2.0f %%) | Adaptive %+.2f (%2.0f %%) | máximo giro fijo %.2f (%2.0f %%)\n", c.name.toRawUTF8(),
                     off.meanCoherence, 100 * off.timeInPhase, live.meanCoherence, 100 * live.timeInPhase, off.oracle, 100 * off.oracleTimeInPhase);
        // El plugin: Adaptive con Phase lock encendido y apagado (apagado tiene que sonar igual que Adaptive solo).
        const auto lockAt = [] (float on) { return [on] (ApeScapeProcessor& p) { setParam (p, "interaction", 1.0f); setParam (p, "adapt_lock", on); }; };
        const auto adaptiveOut = renderPlugin (rate, c.kick, c.bass, adaptiveOn, latency);
        const int adaptiveLatency = latency;
        const auto lock100 = renderPlugin (rate, c.kick, c.bass, lockAt (1.0f), latency);
        const int lockLatency = latency;
        const auto lock0 = renderPlugin (rate, c.kick, c.bass, lockAt (0.0f), latency);
        float difference = 0.0f;
        for (size_t i = 0; i < lock0.size(); ++i) difference = std::max (difference, std::abs (lock0[i] - adaptiveOut[i]));
        const auto r100 = heard (c.kick, lock100, c.onsets, c.from, rate);
        // Desvío que añade Phase lock: contra la salida de Adaptive (las dos pasan por la red de fase, cuya dispersión se anula).
        const auto d100 = pitchDeviation (adaptiveOut, lock100, rate, c.from);
        std::printf ("         plugin: Adaptive + Phase lock %+.2f (%2.0f %%, peor %+.2f) | desvío de tono que añade: %.2f / %.2f st (>1 st %2.0f %%, >3 st %2.0f %%)"
                     " | latencia %d -> %d muestras | apagado = Adaptive: diferencia %.1g\n",
                     r100.meanCoherence, 100 * r100.timeInPhase, r100.worstCoherence, d100.meanSemis, d100.p95Semis, 100 * d100.over1, 100 * d100.over3,
                     adaptiveLatency, lockLatency, (double) difference);
        results.push_back ({ c.name, c.synthetic, live.meanCoherence, r100.meanCoherence, live.worstCoherence, r100.worstCoherence, difference });

        const auto wavDir = juce::SystemStats::getEnvironmentVariable ("APE_WAV_DIR", {});
        if (wavDir.isNotEmpty())
        {
            // Para escuchar: kick + bajo y bajo solo, con Adaptive y con Phase lock al 100 % (el plugin), a -6 dBFS de pico común.
            const auto slug = c.name.retainCharacters ("abcdefghijklmnopqrstuvwxyz0123456789 ").trim().replaceCharacter (' ', '_');
            const auto write = [&] (const juce::String& what, const std::vector<float>& bass, bool withKick)
            {
                juce::AudioBuffer<float> b (2, (int) bass.size());
                float peak = 0.0f;
                for (int i = 0; i < b.getNumSamples(); ++i)
                {
                    const float v = bass[(size_t) i] + (withKick ? c.kick[(size_t) i] : 0.0f);
                    b.setSample (0, i, v);
                    b.setSample (1, i, v);
                    peak = std::max (peak, std::abs (v));
                }
                b.applyGain (peak > 0.0f ? 0.5f / peak : 1.0f);
                const auto file = juce::File (wavDir).getChildFile (slug + "_" + what + ".wav");
                file.deleteFile();
                juce::WavAudioFormat wav;
                std::unique_ptr<juce::AudioFormatWriter> writer (wav.createWriterFor (new juce::FileOutputStream (file), rate, 2, 24, {}, 0));
                if (writer != nullptr)
                    writer->writeFromAudioSampleBuffer (b, 0, b.getNumSamples());
            };
            write ("1_kick+bajo_Adaptive", adaptiveOut, true);
            write ("2_kick+bajo_PhaseLock", lock100, true);
            write ("3_bajo_solo_Adaptive", adaptiveOut, false);
            write ("4_bajo_solo_PhaseLock", lock100, false);
        }
        if (juce::SystemStats::getEnvironmentVariable ("APE_PROTOTIPO", {}).isEmpty())
            continue;
        for (const double semis : { 100.0, 6.0, 3.0, 1.0, 0.5 })
        {
            auto settings = base;
            settings.maxSemis = semis;
            LockStats st;
            const auto locked = phaseLock (plain, c.kick, c.onsets, rate, settings, st, c.from);
            const auto r = heard (c.kick, locked, c.onsets, c.from, rate);
            std::printf ("         prototipo %-9s %+.2f (%2.0f %%, peor %+.2f) | desvío %.2f / %.2f st, >1 st %2.0f %%, >3 st %2.0f %%\n",
                         semis > 50 ? "sin límite" : (juce::String (semis, 1) + " st").toRawUTF8(), r.meanCoherence, 100 * r.timeInPhase, r.worstCoherence,
                         st.meanSemis, st.p95Semis, 100 * st.over1, 100 * st.over3);
        }
    }

    // Comprobaciones con el plugin: en fase casi todo el golpe; apagado, idéntico a Adaptive; y la anticipación mínima.
    for (const auto& r : results)
    {
        const auto numbers = juce::String::fromUTF8 ("Adaptive ") + juce::String (r.adaptive, 2) + juce::String::fromUTF8 (" → con Phase lock ")
                             + juce::String (r.lock, 2) + " (peor golpe " + juce::String (r.adaptiveWorst, 2) + juce::String::fromUTF8 (" → ")
                             + juce::String (r.lockWorst, 2) + ")";
        if (r.synthetic)
            check (r.lock > 0.85 && r.lock > r.adaptive + 0.4 && r.lockWorst > r.adaptiveWorst,
                   "Phase lock, " + r.name + juce::String::fromUTF8 (": kick y bajo en fase casi todo el golpe (> 0,85)"), numbers);
        else
            check (r.lock > r.adaptive + 0.25 && r.lockWorst > r.adaptiveWorst - 0.05,
                   "Phase lock, " + r.name + juce::String::fromUTF8 (" (material real): mucho mejor que Adaptive y ningún golpe peor"), numbers);
        check (r.zeroDifference == 0.0f, "Phase lock apagado, " + r.name + juce::String::fromUTF8 (": suena exactamente igual que Adaptive"),
               juce::String (r.zeroDifference));
    }
    {
        int latency = 0;
        const auto& k0 = cases.front();
        renderPlugin (rate, k0.kick, k0.bass, [] (ApeScapeProcessor& p) { setParam (p, "interaction", 1.0f); setParam (p, "adapt_look", 30.0f); }, latency);
        const int without = latency;
        const auto short30 = renderPlugin (rate, k0.kick, k0.bass, [] (ApeScapeProcessor& p)
                                           { setParam (p, "interaction", 1.0f); setParam (p, "adapt_look", 30.0f); setParam (p, "adapt_lock", 1.0f); }, latency);
        const auto r = heard (k0.kick, short30, k0.onsets, k0.from, rate);
        check (without == (int) (0.030 * rate) && latency == (int) (0.080 * rate) && r.meanCoherence > 0.85,
               juce::String::fromUTF8 ("Phase lock con Anticipación 30 ms: sube la latencia a 80 ms y sigue en fase"),
               juce::String (without) + " -> " + juce::String (latency) + " muestras, fase " + juce::String (r.meanCoherence, 2));
    }
    // Ø y Delay puestos (analiza el bajo tal como suena) y otras frecuencias de muestreo (otro diezmado).
    {
        int latency = 0;
        const auto& m = cases[1];
        const auto with = [&] (const char* id, float value)
        {
            return heard (m.kick, renderPlugin (rate, m.kick, m.bass, [id, value] (ApeScapeProcessor& p)
                                                { setParam (p, "interaction", 1.0f); setParam (p, "adapt_lock", 1.0f); setParam (p, id, value); }, latency),
                          m.onsets, m.from, rate).meanCoherence;
        };
        const double inverted = with ("align_invert", 1.0f), delayed = with ("align_delay", 4.0f);
        check (inverted > 0.85 && delayed > 0.85, juce::String::fromUTF8 ("Phase lock con Ø y con 4 ms de Delay: sigue en fase"),
               juce::String::fromUTF8 ("con Ø ") + juce::String (inverted, 2) + ", con Delay " + juce::String (delayed, 2));
    }
    // Encender y apagar el botón mientras suena, también en mitad de un golpe (en Ableton, apagarlo así daba un clic): la energía
    // por encima de 1 kHz alrededor de cada cambio no puede pasar de la de los dos estados estables en ese mismo instante.
    {
        const auto& m = cases[1];
        int latency = 0;
        const auto steadyOff = renderPlugin (rate, m.kick, m.bass, adaptiveOn, latency);
        const auto steadyOn = renderPlugin (rate, m.kick, m.bass, [] (ApeScapeProcessor& p) { setParam (p, "interaction", 1.0f); setParam (p, "adapt_lock", 1.0f); }, latency);
        struct Switch { double at; bool on; };
        // Muchos cambios, cada uno en un punto distinto del golpe (en Ableton, 1 de 10 caía donde el giro pasaba media vuelta).
        std::vector<Switch> switches;
        for (double t = 2.5; t < seconds - 0.5; t += 0.173)
            switches.push_back ({ t, switches.size() % 2 == 0 });
        size_t next = 0;
        const auto toggled = renderPlugin (rate, m.kick, m.bass, adaptiveOn, latency, false, 1.0, [&] (ApeScapeProcessor& p, double t)
        {
            while (next < switches.size() && t >= switches[next].at)
                setParam (p, "adapt_lock", switches[next++].on ? 1.0f : 0.0f);
        });
        const auto highEnergy = [&] (const std::vector<float>& x, int centre)
        {
            const int half = (int) (0.010 * rate), length = 2 * half;
            std::vector<double> frame ((size_t) length);
            for (int i = 0; i < length; ++i)
                frame[(size_t) i] = x[(size_t) (centre - half + i)] * 0.5 * (1.0 - std::cos (juce::MathConstants<double>::twoPi * i / (length - 1)));
            // Paso alto de 1 kHz de orden alto con diferencias: tercera diferencia (realza los clics, deja los graves en nada).
            double e = 0.0;
            for (int i = 3; i < length; ++i)
            {
                const double d = frame[(size_t) i] - 3.0 * frame[(size_t) i - 1] + 3.0 * frame[(size_t) i - 2] - frame[(size_t) i - 3];
                e += d * d;
            }
            return e;
        };
        // Suelo: 60 dB por debajo de los agudos de los propios ataques de nota del bajo. Una subida sobre un silencio casi total
        // no es un clic (sin suelo, +6 dB sobre -100 dB contaba igual que sobre el ataque); el fundido de 2 ms que daba clic
        // en Ableton queda 30-45 dB bajo los ataques, así que este suelo lo sigue viendo.
        double loudest = 0.0;
        for (int c = (int) (1.0 * rate); c < n - (int) (1.0 * rate); c += (int) (0.002 * rate))
            loudest = std::max (loudest, highEnergy (steadyOff, c));
        const double floor = loudest * 1.0e-6;
        double worst = -100.0, worstAt = 0.0;
        for (const auto& sw : switches)
        {
            const int expected = (int) (sw.at * rate) - latency;
            for (int c = expected - (int) (0.02 * rate); c < expected + (int) (0.06 * rate); c += (int) (0.002 * rate))
            {
                const double reference = std::max ({ highEnergy (steadyOff, c), highEnergy (steadyOn, c), floor });
                const double excess = 10.0 * std::log10 ((highEnergy (toggled, c) + 1e-14) / reference);
                if (excess > worst) { worst = excess; worstAt = (double) c / rate; }
                const double rawExcess = 10.0 * std::log10 ((highEnergy (toggled, c) + 1e-20) / std::max ({ highEnergy (steadyOff, c), highEnergy (steadyOn, c), 1e-20 }));
                if (rawExcess > 6.0 && juce::SystemStats::getEnvironmentVariable ("APE_DEBUG_CLIC", {}).isNotEmpty())
                    std::printf ("         cambio a %s en %.3f s (%.0f ms tras el golpe): %+.1f dB en %.3f s (sin suelo %+.1f; agudos: real %.1f, apagado %.1f, encendido %.1f dB; suelo %.1f dB)\n",
                                 sw.on ? "on " : "off", sw.at, 1000.0 * std::fmod (sw.at - latency / rate, 0.5), excess, (double) c / rate, rawExcess,
                                 10.0 * std::log10 (highEnergy (toggled, c) + 1e-20), 10.0 * std::log10 (highEnergy (steadyOff, c) + 1e-20),
                                 10.0 * std::log10 (highEnergy (steadyOn, c) + 1e-20), 10.0 * std::log10 (floor + 1e-20));
            }
        }
        check (worst < 3.0, juce::String::fromUTF8 ("Phase lock: encenderlo y apagarlo mientras suena (también en mitad de un golpe) no da clics"),
               juce::String (switches.size()) + juce::String::fromUTF8 (" cambios, peor exceso de agudos ") + juce::String (worst, 1) + " dB en " + juce::String (worstAt, 2) + " s");
    }
    for (const double otherRate : { 44100.0, 96000.0 })
    {
        const auto k2 = testsignals::make ("kick", otherRate, seconds);
        const auto bass2 = melodyBass ((int) k2.audio.size(), otherRate, { 55.0, 41.2, 49.0, 65.4, 55.0, 73.4, 49.0, 41.2 }, true, 0.5, 0.0);
        int latency = 0;
        const auto adaptive2 = heard (k2.audio, renderPlugin (otherRate, k2.audio, bass2, adaptiveOn, latency), k2.onsets, from, otherRate);
        const auto locked2 = heard (k2.audio, renderPlugin (otherRate, k2.audio, bass2, [] (ApeScapeProcessor& p)
                                                            { setParam (p, "interaction", 1.0f); setParam (p, "adapt_lock", 1.0f); }, latency),
                                    k2.onsets, from, otherRate);
        check (locked2.meanCoherence > 0.85, juce::String::fromUTF8 ("Phase lock a ") + juce::String (otherRate, 0) + juce::String::fromUTF8 (" Hz, melodía: en fase"),
               juce::String (adaptive2.meanCoherence, 2) + juce::String::fromUTF8 (" → ") + juce::String (locked2.meanCoherence, 2));
    }
}

void runNotes()
{
    const double rate = 48000.0, seconds = 16.0;
    const auto k = testsignals::make ("kick", rate, seconds);
    const int n = (int) k.audio.size();
    const auto melody = [&] (std::vector<double> notes, bool retrigger, double noteSeconds, double offsetSeconds)
    {
        return melodyBass (n, rate, std::move (notes), retrigger, noteSeconds, offsetSeconds);
    };
    struct Case { const char* name; std::vector<float> bass; bool steady; bool freeRunning; };
    std::vector<Case> cases = {
        { "misma nota (55 Hz), ataque en cada golpe", melody ({ 55.0 }, true, 0.5, 0.0), true, false },
        { "misma nota (55 Hz), oscilador libre", melody ({ 55.0 }, false, 0.5, 0.0), true, true },
        { "misma nota (50,3 Hz), oscilador libre", melody ({ 50.3 }, false, 0.5, 0.0), true, true },
        { "misma nota que el kick (50 Hz), oscilador libre (25 ciclos por tiempo: misma fase en cada golpe)", melody ({ 50.0 }, false, 0.5, 0.0), true, false },
        { "melodía (55-41-49-65 Hz), una nota por golpe, ataque", melody ({ 55.0, 41.2, 49.0, 65.4, 55.0, 73.4, 49.0, 41.2 }, true, 0.5, 0.0), false, false },
        { "melodía (55-41-49-65 Hz), una nota por golpe, oscilador libre", melody ({ 55.0, 41.2, 49.0, 65.4, 55.0, 73.4, 49.0, 41.2 }, false, 0.5, 0.0), false, true },
        { "melodía a corcheas, notas a contratiempo", melody ({ 49.0, 55.0, 61.7, 41.2, 55.0, 46.2 }, true, 0.25, 0.125), false, false },
        { "melodía, cada nota 20 ms antes del kick", melody ({ 55.0, 41.2, 49.0, 65.4 }, true, 0.5, -0.02), false, false },
    };
    std::printf ("       Fase en graves kick-bajo tal como suena (250 ms tras cada golpe; +1 en fase, -1 en contrafase), su techo con el mejor giro por golpe, y ganancia de la suma\n");
    for (const auto& c : cases)
    {
        int latency = 0;
        const auto plain = renderPlugin (rate, k.audio, c.bass, {}, latency);
        const auto off = heard (k.audio, plain, k.onsets, 2.0, rate);
        const auto adaptiveOut = renderPlugin (rate, k.audio, c.bass, [] (ApeScapeProcessor& p) { setParam (p, "interaction", 1.0f); }, latency);
        const auto on = heard (k.audio, adaptiveOut, k.onsets, 2.0, rate);
        const auto autoOut = renderPlugin (rate, k.audio, c.bass, {}, latency, true, 1.0);
        const auto withAuto = heard (k.audio, autoOut, k.onsets, 9.0, rate);
        const auto autoText = lastAutoSummary;
        const auto autoReport = lastAutoReport;
        std::printf ("       %-62s sin nada %+.2f (peor %+.2f, %+.1f dB) | techo por golpe %.2f | Adaptive %+.2f (peor %+.2f, %+.1f dB) | Auto %+.2f [%s]\n",
                     juce::String::fromUTF8 (c.name).toRawUTF8(), off.meanCoherence, off.worstCoherence, off.meanGainDb, off.oracle,
                     on.meanCoherence, on.worstCoherence, on.meanGainDb, withAuto.meanCoherence, autoText.toRawUTF8());
        std::printf ("         %% del tiempo en fase: sin nada %.0f %%, con Adaptive %.0f %%, con el mejor giro posible por golpe %.0f %%\n",
                     100.0 * off.timeInPhase, 100.0 * on.timeInPhase, 100.0 * off.oracleTimeInPhase);
        std::printf ("         Auto por dentro: previsto %.3f, antes %.3f, coherencia por golpe %.3f, consistencia %.3f, golpes %d\n",
                     autoReport.estimate.predicted, autoReport.estimate.measuredBefore, autoReport.estimate.perHitCoherence,
                     autoReport.estimate.consistency, autoReport.estimate.hits);
        const auto name = juce::String::fromUTF8 (c.name);
        const auto numbers = juce::String (off.meanCoherence, 2) + juce::String::fromUTF8 (" → ") + juce::String (on.meanCoherence, 2)
                             + " (techo " + juce::String (off.oracle, 2) + ", peor golpe " + juce::String (off.worstCoherence, 2)
                             + juce::String::fromUTF8 (" → ") + juce::String (on.worstCoherence, 2) + ")";
        // Adaptive: corrige golpe a golpe y se acerca a lo máximo que permite un giro por golpe.
        check (on.meanCoherence > off.meanCoherence + 0.2 && on.meanCoherence > (c.steady ? 0.8 : 0.6) * off.oracle && on.worstCoherence > off.worstCoherence,
               "Adaptive, " + name + juce::String::fromUTF8 (": pone en fase cada golpe (cerca del techo) y el peor golpe mejora"), numbers);
        // Auto: un ajuste fijo solo si de verdad mejora lo que suena; si la fase cambia en cada golpe, remite a Adaptive.
        if (autoReport.applied)
            check (withAuto.meanCoherence > off.meanCoherence + 0.1, "Auto, " + name + ": lo que aplica mejora lo que suena",
                   juce::String (off.meanCoherence, 2) + juce::String::fromUTF8 (" → ") + juce::String (withAuto.meanCoherence, 2) + " | " + autoText);
        else
            check (autoReport.status == ape::AlignStatus::variesPerHit, "Auto, " + name + juce::String::fromUTF8 (": no aplica nada y remite a Adaptive"), autoText);
        if (c.steady && ! c.freeRunning)
            check (autoReport.applied && withAuto.meanCoherence > 0.9 * off.oracle,
                   "Auto, " + name + juce::String::fromUTF8 (": misma nota con la misma fase en cada golpe, la pone en fase (cerca del techo)"),
                   juce::String (withAuto.meanCoherence, 2) + " de " + juce::String (off.oracle, 2));
        if (c.freeRunning)
            check (autoReport.status == ape::AlignStatus::variesPerHit, "Auto, " + name + juce::String::fromUTF8 (": dice que la fase cambia en cada golpe"), autoText);
    }
}
}

int main (int argc, char* argv[])
{
    juce::ScopedJuceInitialiser_GUI init;
    std::setvbuf (stdout, nullptr, _IONBF, 0);
    const bool quick = argc > 1 && juce::String (argv[1]) == "rapido";
    if (argc > 1 && juce::String (argv[1]) == "notas")
    {
        runNotes();
        std::printf (failures == 0 ? "\nTODO CORRECTO (0 fallos)\n" : "\nFALLOS: %d\n", failures);
        return failures == 0 ? 0 : 1;
    }
    if (argc > 5 && juce::String (argv[1]) == "archivo")
    {
        // Medida de una grabación (por ejemplo, de Ableton): kick y bajo tal como sonaron, de `desde` a `hasta` segundos.
        // Uso: ApeAlignTests.exe archivo kick.wav bajo.wav desde hasta
        const double rate = 48000.0, from = juce::String (argv[4]).getDoubleValue(), to = juce::String (argv[5]).getDoubleValue();
        auto kick = loadMono (juce::File (juce::String (argv[2])), rate, to), bass = loadMono (juce::File (juce::String (argv[3])), rate, to);
        if (kick.empty() || bass.empty())
        {
            std::printf ("no se pueden leer los archivos\n");
            return 1;
        }
        const auto onsets = findOnsets (kick, rate);
        const auto r = heard (kick, bass, onsets, from, rate);
        std::printf ("%s - %s s: %d golpes, fase %+.2f (en fase %.0f %% del tiempo, peor golpe %+.2f), máximo con un giro fijo por golpe %.2f\n",
                     argv[4], argv[5], r.hits, r.meanCoherence, 100.0 * r.timeInPhase, r.worstCoherence, r.oracle);
        return 0;
    }
    if (argc > 1 && juce::String (argv[1]) == "fase")
    {
        runPhaseLock();
        std::printf (failures == 0 ? "\nTODO CORRECTO (0 fallos)\n" : "\nFALLOS: %d\n", failures);
        return failures == 0 ? 0 : 1;
    }
    if (argc > 1 && juce::String (argv[1]) == "aprender")
    {
        runLearn();
        std::printf (failures == 0 ? "\nTODO CORRECTO (0 fallos)\n" : "\nFALLOS: %d\n", failures);
        return failures == 0 ? 0 : 1;
    }
    if (argc > 1 && juce::String (argv[1]) == "real")
    {
        runReal();
        std::printf (failures == 0 ? "\nTODO CORRECTO (0 fallos)\n" : "\nFALLOS: %d\n", failures);
        return failures == 0 ? 0 : 1;
    }
    using S = ape::AlignStatus;
    const auto u8 = [] (const char* t) { return juce::String::fromUTF8 (t); };
    const auto kickAt = [] (double rate) { return testsignals::make ("kick", rate, 12.0); };
    const auto unchanged = [] (const Outcome& o) { return std::abs (o.delayMs) < 0.005f && ! o.invert && std::abs (o.phase) < 0.05f && ! o.result.applied; };

    // 1. Señales idénticas: alineadas, invertidas y desplazadas (bajo adelantado: hay que retrasarlo).
    {
        const double rate = 48000.0;
        const auto k = kickAt (rate);
        auto o = runAuto (rate, 512, k.audio, k.audio, k.onsets, 1.1);
        check (o.finished && unchanged (o) && o.result.status == S::alreadyAligned && o.after > 0.99,
               u8 ("idénticas y alineadas: dice que ya suman y no cambia nada"), describe (o));

        std::vector<float> inverted (k.audio.size());
        for (size_t i = 0; i < inverted.size(); ++i) inverted[i] = -k.audio[i];
        o = runAuto (rate, 512, k.audio, inverted, k.onsets, 1.1);
        check (o.finished && std::abs (o.delayMs) < 0.005f && o.invert && o.after > 0.99 && o.result.estimate.timeDefined,
               u8 ("idénticas e invertidas: invierte, sin retardo"), describe (o));

        for (const double ms : { 0.01, 0.5, 1.0, 3.7, 8.25, 15.0, 19.5 })
        {
            const auto early = shifted (k.audio, -ms * 0.001 * rate, 0.8f);
            o = runAuto (rate, 512, k.audio, early, k.onsets, 1.1);
            const bool tiny = ms < 0.05;      // media muestra: no compensa cambiar nada
            check (o.finished && (tiny ? unchanged (o) : (std::abs (o.delayMs - (float) ms) < 0.011f && ! o.invert && o.after > 0.999)),
                   u8 ("idénticas, bajo adelantado ") + juce::String (ms, 2) + (tiny ? u8 (" ms: no toca nada") : u8 (" ms: lo retrasa justo eso")), describe (o));
        }

        const auto earlyInverted = shifted (k.audio, -2.4 * 0.001 * rate, -0.6f);
        o = runAuto (rate, 512, k.audio, earlyInverted, k.onsets, 1.1);
        check (o.finished && std::abs (o.delayMs - 2.4f) < 0.011f && o.invert && o.after > 0.999,
               u8 ("idénticas, adelantado 2,4 ms e invertido: retrasa e invierte (dos correcciones distintas)"), describe (o));

        // Bajo que llega tarde: no se puede adelantar sin latencia. Lo dice y solo propone una mejora en graves, con poco retardo.
        const auto late = shifted (k.audio, 4.0 * 0.001 * rate, 0.8f);
        o = runAuto (rate, 512, k.audio, late, k.onsets, 1.1);
        check (o.finished && o.result.estimate.bassLate && std::abs (o.result.estimate.lagMs + 4.0) < 0.05 && o.delayMs < 5.0f
                   && o.after > o.before + 0.3 && o.result.detail.contains (u8 ("tarde")),
               u8 ("bajo 4 ms tarde: lo detecta y solo mejora la suma en graves"), describe (o));

        // Pulsar Auto con la cola de un kick sonando (30 ms después del golpe): espera al siguiente ataque.
        const auto early5 = shifted (k.audio, -5.0 * 0.001 * rate, 0.8f);
        o = runAuto (rate, 512, k.audio, early5, k.onsets, 1.03);
        check (o.finished && std::abs (o.delayMs - 5.0f) < 0.011f && ! o.invert && o.after > 0.999,
               u8 ("pulsar Auto a mitad de un kick: espera al siguiente golpe"), describe (o));

        // Ataque poco definido: kick con 15 ms de entrada gradual.
        auto soft = k.audio;
        for (const int onset : k.onsets)
            for (int i = 0; i < (int) (0.015 * rate) && onset + i < (int) soft.size(); ++i)
                soft[(size_t) (onset + i)] *= (float) i / (float) (0.015 * rate);
        const auto softEarly = shifted (soft, -3.0 * 0.001 * rate, 0.8f);
        o = runAuto (rate, 512, soft, softEarly, k.onsets, 1.1);
        check (o.finished && std::abs (o.delayMs - 3.0f) < 0.011f && ! o.invert && o.after > 0.999,
               u8 ("kick de ataque lento (15 ms): encuentra los 3 ms"), describe (o));

        // Fase girada a mano antes de Auto: Auto mide lo que suena con ese giro y lo respeta; nunca empeora lo que suena.
        o = runAuto (rate, 512, k.audio, early5, k.onsets, 1.1, true, [] (ApeScapeProcessor& p) { setParam (p, "align_phase", 90.0f); });
        check (o.finished && std::abs (o.phase - 90.0f) < 0.05f && o.after >= o.before - 0.01,
               u8 ("con Fase girada a 90°: respeta la Fase y no empeora lo que suena"), describe (o));
    }

    // 2. Kick y bajo distintos. Lo que se puede conseguir, medido aparte por fuerza bruta (docs/13-auto-align.md).
    {
        const double rate = 48000.0;
        const auto k = kickAt (rate);
        const int n = (int) k.audio.size();
        const auto pluckAt = [&] (double offsetMs, double sign)
        {
            std::vector<float> pluck ((size_t) n, 0.0f);
            for (const int onset : k.onsets)
            {
                const int start = onset + (int) std::lround (offsetMs * 0.001 * rate);
                for (int i = 0; i < (int) (0.45 * rate) && start + i < n; ++i)
                    if (start + i >= 0)
                        pluck[(size_t) (start + i)] += (float) (sign * (0.6 * std::sin (2.0 * 3.141592653589793 * 60.0 * i / rate) * std::exp (-i / (0.12 * rate))
                                                                        + 0.15 * std::sin (2.0 * 3.141592653589793 * 180.0 * i / rate) * std::exp (-i / (0.05 * rate))));
            }
            return pluck;
        };

        // Pluck de 60 Hz, 2 ms antes del kick y en contrafase: invertir es casi lo mejor posible (0,38 de 0,42) sin
        // mover el bajo; el máximo absoluto pide 16 ms de retardo, un flam que la medida de fase no ve.
        auto o = runAuto (rate, 512, k.audio, pluckAt (-2.0, -1.0), k.onsets, 1.1);
        check (o.finished && o.invert && o.delayMs <= 3.0f && o.after > o.before + 0.5 && o.after > 0.3 && ! o.result.estimate.timeDefined,
               u8 ("kick + bajo pluck 60 Hz en contrafase: invierte, sin un retardo largo"), describe (o));

        // El mismo pluck en fase y 6 ms detrás del kick: otra posición; lo que haga tiene que mejorar o no tocar nada.
        o = runAuto (rate, 512, k.audio, pluckAt (6.0, 1.0), k.onsets, 1.1);
        check (o.finished && (o.result.applied ? o.after > o.before + 0.04 : unchanged (o)) && o.delayMs <= 10.0f,
               u8 ("kick + pluck 6 ms detrás: mejora de verdad o no toca nada"), describe (o));

        // Bajo sostenido a 50 Hz (la nota del cuerpo del kick) en contrafase: se corrige con polaridad y menos de media onda.
        std::vector<float> sustained ((size_t) n);
        for (int i = 0; i < n; ++i)
            sustained[(size_t) i] = (float) (-0.5 * std::sin (2.0 * 3.141592653589793 * 50.0 * i / rate));
        o = runAuto (rate, 512, k.audio, sustained, k.onsets, 1.1);
        check (o.finished && o.after > o.before + 0.15 && o.after > 0.3 && o.delayMs < 10.0f,
               u8 ("kick + bajo sostenido de 50 Hz: corrige la fase en graves con menos de media onda"), describe (o));

        // Bajo a 97,3 Hz, con otra fase en cada golpe: no hay nada que alinear; no debe tocar nada.
        std::vector<float> unrelated ((size_t) n);
        for (int i = 0; i < n; ++i)
            unrelated[(size_t) i] = (float) (0.5 * std::sin (2.0 * 3.141592653589793 * 97.3 * i / rate + 0.7));
        o = runAuto (rate, 512, k.audio, unrelated, k.onsets, 1.1);
        check (o.finished && unchanged (o) && (o.result.status == S::noRelation || o.result.status == S::inconsistent),
               u8 ("bajo de 97,3 Hz sin relación estable: no aplica nada"), describe (o));

        // Ruido grave: tampoco hay relación estable.
        std::mt19937 random (5);
        std::normal_distribution<float> gauss (0.0f, 0.2f);
        std::vector<float> noise ((size_t) n);
        LowPass lp (rate, 120.0, 0.7071);
        for (auto& v : noise) v = (float) lp.process (gauss (random));
        o = runAuto (rate, 512, k.audio, noise, k.onsets, 1.1);
        check (o.finished && unchanged (o) && (o.result.status == S::noRelation || o.result.status == S::inconsistent),
               u8 ("ruido grave sin relación: no aplica nada"), describe (o));

        // Bajo solo de agudos (por encima de 400 Hz): no tiene graves con los que sumar.
        std::vector<float> treble ((size_t) n);
        for (int i = 0; i < n; ++i)
            treble[(size_t) i] = (float) (0.4 * std::sin (2.0 * 3.141592653589793 * 880.0 * i / rate));
        o = runAuto (rate, 512, k.audio, treble, k.onsets, 1.1);
        check (o.finished && unchanged (o) && o.result.status == S::bassTooWeak, u8 ("bajo sin graves: lo dice y no toca nada"), describe (o));
    }

    // 3. Sin sidechain útil: lo dice y no toca nada.
    {
        const double rate = 48000.0;
        const auto k = kickAt (rate);
        std::vector<float> silence (k.audio.size(), 0.0f);
        auto o = runAuto (rate, 512, silence, k.audio, k.onsets, 1.1);
        check (o.finished && unchanged (o) && o.result.status == S::noKick, u8 ("sidechain en silencio: no llega ningún kick"), describe (o));
        o = runAuto (rate, 512, k.audio, k.audio, k.onsets, 1.1, false);
        check (o.finished && unchanged (o) && o.result.status == S::noKick, u8 ("sidechain desconectado: no llega ningún kick"), describe (o));
        std::vector<float> faint (k.audio.size());
        for (size_t i = 0; i < faint.size(); ++i) faint[i] = 0.0003f * k.audio[i];
        o = runAuto (rate, 512, faint, k.audio, k.onsets, 1.1);
        check (o.finished && unchanged (o) && o.result.status == S::noKick, u8 ("sidechain casi inaudible (-70 dB): no llega ningún kick"), describe (o));
    }

    // 3b. Proyecto parado: se pulsa Auto y no llega audio. Tiene que terminar solo (unos 3 s) y decirlo.
    {
        auto owner = std::make_unique<ApeScapeProcessor>();
        auto& p = *owner;
        p.setRateAndBufferSizeDetails (48000.0, 512);
        p.prepareToPlay (48000.0, 512);
        pump (100);
        setParam (p, "align_auto", 1.0f);
        const double started = juce::Time::getMillisecondCounterHiRes();
        while (param (p, "align_auto") > 0.5f && juce::Time::getMillisecondCounterHiRes() - started < 8000.0)
            pump (50);
        const double took = (juce::Time::getMillisecondCounterHiRes() - started) / 1000.0;
        check (param (p, "align_auto") < 0.5f && p.getLastAutoAlign().status == ape::AlignStatus::noKick && ! p.getLastAutoAlign().applied && took < 5.0,
               u8 ("proyecto parado: Auto termina solo y avisa"), juce::String (took, 1) + " s | " + p.getLastAutoAlign().summary.replace ("\n", " "));
    }

    // 3c. Sin preparar (sin frecuencia de muestreo): pulsar Auto no puede quedarse encendido para siempre.
    {
        auto owner = std::make_unique<ApeScapeProcessor>();
        auto& p = *owner;
        setParam (p, "align_auto", 1.0f);
        pump (300);
        check (param (p, "align_auto") < 0.5f && ! p.getLastAutoAlign().applied, u8 ("plugin sin preparar: Auto se suelta solo"));
    }

    // 4. Frecuencias de muestreo y tamaños de bloque.
    if (! quick)
        for (const double rate : { 44100.0, 48000.0, 96000.0 })
            for (const int block : { 64, 441, 2048 })
            {
                const auto k = kickAt (rate);
                const auto early = shifted (k.audio, -6.3 * 0.001 * rate, -0.8f);
                const auto o = runAuto (rate, block, k.audio, early, k.onsets, 1.1);
                check (o.finished && std::abs (o.delayMs - 6.3f) < 0.011f && o.invert && o.after > 0.999,
                       juce::String (rate, 0) + " Hz, bloques de " + juce::String (block) + u8 (": 6,3 ms e invertido"), describe (o));
            }

    std::printf (failures == 0 ? "\nTODO CORRECTO (0 fallos)\n" : "\nFALLOS: %d\n", failures);
    return failures == 0 ? 0 : 1;
}
