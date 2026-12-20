// Pruebas de la Fase 7: multibanda, giro de fase, alineación, RingMod, Spectra y Adaptive. Sin framework.
#include "../src/dsp/Engine.h"
#include "TestSignals.h"

#include <complex>
#include <cstdio>
#include <vector>

namespace
{
int failures = 0;
using testsignals::twoPi;

void check (bool ok, const char* what, double value = 0.0)
{
    std::printf ("[%s] %s (%g)\n", ok ? "PASS" : "FAIL", what, value);
    failures += ok ? 0 : 1;
}

double db (double x) { return 20.0 * std::log10 (std::max (std::abs (x), 1.0e-12)); }

// Amplitud y fase de la componente de frecuencia f en x[from, to).
std::complex<double> component (const std::vector<float>& x, double f, double rate, int from, int to)
{
    std::complex<double> sum = 0.0;
    for (int n = from; n < to; ++n)
        sum += (double) x[(size_t) n] * std::exp (std::complex<double> (0.0, -twoPi * f * n / rate));
    return 2.0 * sum / (double) (to - from);
}

// Respuesta en frecuencia de una respuesta al impulso.
std::complex<double> response (const std::vector<double>& ir, double f, double rate)
{
    std::complex<double> sum = 0.0;
    for (size_t n = 0; n < ir.size(); ++n)
        sum += ir[n] * std::exp (std::complex<double> (0.0, -twoPi * f * (double) n / rate));
    return sum;
}

std::vector<float> tone (double f, double amp, double rate, double seconds)
{
    std::vector<float> out ((size_t) (seconds * rate));
    for (size_t n = 0; n < out.size(); ++n)
        out[n] = (float) (amp * std::sin (twoPi * f * (double) n / rate));
    return out;
}

// Pasa `main` (mono) por el motor con `side` en el sidechain. Devuelve la salida y la latencia declarada.
std::vector<float> run (double rate, const ape::EngineParams& params, std::vector<float> main, const std::vector<float>* side, int* latency = nullptr,
                        ape::Engine* external = nullptr)
{
    ape::Engine local;
    auto& engine = external != nullptr ? *external : local;
    engine.prepare (rate, 256);
    if (latency != nullptr)
        *latency = engine.latencySamples (params);
    const int frames = (int) main.size();
    for (int start = 0; start < frames; start += 256)
    {
        const int n = std::min (256, frames - start);
        float* channel[1] = { main.data() + start };
        const float* sidechain[1] = { side != nullptr ? side->data() + start : nullptr };
        ape::TransportInfo transport { 120.0, (double) start / rate * 2.0, true, true };
        engine.process (channel, 1, sidechain, side != nullptr ? 1 : 0, n, transport, params);
    }
    return main;
}

ape::EngineParams neutral()
{
    ape::EngineParams params;          // todas las etapas apagadas: solo actúa lo que cada prueba encienda
    return params;
}

void crossoverTests (double rate)
{
    const char* names[] = { "6", "12", "24", "48" };
    const double nominal[] = { -6.0, -12.0, -24.0, -48.0 };
    for (int slope = 0; slope < 4; ++slope)
    {
        ape::ThreeBandSplitter splitter;
        splitter.prepare (rate);
        splitter.setCrossovers (100.0, 500.0, (ape::CrossoverSlope) slope);
        const size_t length = (size_t) rate;
        std::vector<double> low (length), mid (length), high (length), sum (length);
        double exact = 0.0;
        for (size_t n = 0; n < length; ++n)
        {
            const double x = n == 0 ? 1.0 : 0.0;
            splitter.process (x, low[n], mid[n], high[n]);
            sum[n] = low[n] + mid[n] + high[n];
            exact = std::max (exact, std::abs (sum[n] - x));
        }

        double flatness = 0.0;
        for (const double f : { 25.0, 50.0, 100.0, 200.0, 500.0, 1000.0, 4000.0, 12000.0 })
            flatness = std::max (flatness, std::abs (db (std::abs (response (sum, f, rate)))));
        const double atCross = db (std::abs (response (low, 100.0, rate)));
        const double measuredSlope = db (std::abs (response (low, 400.0, rate))) - db (std::abs (response (low, 200.0, rate)));

        char label[160];
        std::snprintf (label, sizeof label, "cruce %s dB/oct: suma plana (±%.4f dB), graves a %.2f dB en el cruce, pendiente %.1f dB/oct", names[slope], flatness, atCross, measuredSlope);
        check (flatness < 0.01 && std::abs (atCross - (slope == 0 ? -3.01 : -6.02)) < 0.35 && std::abs (measuredSlope - nominal[slope]) < 1.5, label);
        if (slope == 0)
            check (exact < 1.0e-12, "cruce 6 dB/oct: la suma de las bandas es exactamente la entrada", exact);
    }
}

void hilbertTests (double rate)
{
    double worstAngle = 0.0, worstLevel = 0.0;
    for (const double f : { 20.0, 30.0, 55.0, 110.0, 440.0, 2000.0, 8000.0, 16000.0 })
    {
        ape::HilbertNetwork network;
        network.prepare (rate);
        const int frames = (int) (2.0 * rate);
        std::vector<float> i ((size_t) frames), q ((size_t) frames);
        for (int n = 0; n < frames; ++n)
        {
            double a, b;
            network.process (std::sin (twoPi * f * n / rate), a, b);
            i[(size_t) n] = (float) a;
            q[(size_t) n] = (float) b;
        }
        const int from = frames / 2, to = from + (int) (std::floor (f * 0.9) / f * rate);     // ciclos enteros
        const auto ci = component (i, f, rate, from, to), cq = component (q, f, rate, from, to);
        worstAngle = std::max (worstAngle, std::abs (std::arg (cq / ci) * 180.0 / ape::pi - 90.0));
        worstLevel = std::max ({ worstLevel, std::abs (db (std::abs (ci))), std::abs (db (std::abs (cq))) });
    }
    check (worstAngle < 1.5, "red de fase: Q adelanta 90 grados a I de 20 Hz a 16 kHz (error máx. en grados)", worstAngle);
    check (worstLevel < 0.01, "red de fase: módulo plano (desviación máx. en dB)", worstLevel);
}

void alignmentTests (double rate)
{
    const auto bass = tone (55.0, 0.5, rate, 2.0);
    const int from = (int) rate, to = from + (int) (std::floor (55.0 * 0.9) / 55.0 * rate);

    auto base = neutral();
    base.phaseDegrees = 0.05f;                                   // red activa, giro despreciable
    const auto reference = component (run (rate, base, bass, nullptr), 55.0, rate, from, to);
    double worst = 0.0, worstLevel = 0.0;
    for (const float degrees : { 45.0f, 90.0f, 180.0f, 270.0f })
    {
        auto params = neutral();
        params.phaseDegrees = degrees;
        const auto rotated = component (run (rate, params, bass, nullptr), 55.0, rate, from, to);
        double error = std::arg (rotated / reference) * 180.0 / ape::pi - (degrees - 0.05);
        error = std::remainder (error, 360.0);
        worst = std::max (worst, std::abs (error));
        worstLevel = std::max (worstLevel, std::abs (db (std::abs (rotated) / std::abs (reference))));
    }
    check (worst < 1.5, "Fase: el giro aplicado coincide con el pedido (error máx. en grados)", worst);
    check (worstLevel < 0.2, "Fase: el giro no cambia el nivel (dB)", worstLevel);

    int latency = -1;
    auto off = neutral();
    const auto untouched = run (rate, off, bass, nullptr, &latency);
    bool exact = true;
    for (size_t n = 0; n < bass.size(); ++n)
        exact = exact && untouched[n] == bass[n];
    check (exact && latency == 0, "con todo apagado la señal pasa intacta bit a bit y sin latencia");

    auto inverted = neutral();
    inverted.invert = true;
    const auto flipped = run (rate, inverted, bass, nullptr);
    check (std::abs (flipped[(size_t) from] + bass[(size_t) from]) < 1.0e-6f, "Polaridad: invierte el signo");

    auto delayed = neutral();
    delayed.alignDelayMs = 10.0f;
    std::vector<float> impulse ((size_t) rate, 0.0f);
    impulse[(size_t) (rate / 2)] = 1.0f;
    const auto shifted = run (rate, delayed, impulse, nullptr, &latency);
    int peak = 0;
    for (int n = 0; n < (int) shifted.size(); ++n)
        if (shifted[(size_t) n] > 0.5f)
            peak = n;
    check (peak - (int) (rate / 2) == (int) std::lround (0.010 * rate) && latency == 0, "Delay: 10 ms exactos y sin declarar latencia", peak - (int) (rate / 2));

    // Cambiar el Delay en marcha no produce saltos: con una entrada continua la salida sigue continua.
    ape::GlidingDelay gliding;
    gliding.prepare (rate, 21.0);
    float worstStep = 0.0f, previous = 1.0f;
    for (int n = 0; n < (int) rate; ++n)
    {
        const float out = gliding.process (1.0f, n < rate / 2 ? 100.0 : 700.0);
        if (n > 1000)
            worstStep = std::max (worstStep, std::abs (out - previous));
        previous = out;
    }
    check (worstStep < 1.0e-5f, "Delay: cambiarlo en marcha no produce saltos", worstStep);

    // Fracciones de muestra: un tono de 80 Hz retrasado 3,37 muestras coincide con el tono exacto.
    {
        ape::GlidingDelay fractional;
        fractional.prepare (rate, 21.0);
        double worst = 0.0;
        const double delay = 3.37;
        for (int n = 0; n < (int) rate / 4; ++n)
        {
            const float out = fractional.process ((float) std::sin (2.0 * ape::pi * 80.0 * n / rate), delay);
            if (n > 100)
                worst = std::max (worst, std::abs (out - std::sin (2.0 * ape::pi * 80.0 * (n - delay) / rate)));
        }
        check (worst < 1.0e-5, "Delay: fracciones de muestra exactas en graves (error máx. con 80 Hz)", worst);
    }

    // Al cambiar el Delay, la lectura se desliza: nunca más rápido del 4 % (sin saltos de tono bruscos) y sin el
    // hueco que deja un fundido entre dos lecturas en contrafase (50 Hz, de 0 a 10 ms = media onda).
    {
        ape::GlidingDelay glide;
        glide.prepare (rate, 21.0);
        double fastest = 0.0, last = 0.0, lowest = 1.0;
        for (int n = 0; n < (int) rate; ++n)
        {
            glide.process ((float) std::sin (2.0 * ape::pi * 50.0 * n / rate), n < rate / 4 ? 0.0 : 0.010 * rate);
            const double now = glide.currentDelay();
            fastest = std::max (fastest, now - last);
            last = now;
        }
        // Amplitud a lo largo del cambio: envolvente de |salida| en ventanas de un periodo.
        ape::GlidingDelay again;
        again.prepare (rate, 21.0);
        const int period = (int) (rate / 50.0);
        float windowPeak = 0.0f;
        for (int n = 0; n < (int) rate; ++n)
        {
            const float out = again.process ((float) std::sin (2.0 * ape::pi * 50.0 * n / rate), n < rate / 4 ? 0.0 : 0.010 * rate);
            windowPeak = std::max (windowPeak, std::abs (out));
            if (n % period == period - 1)
            {
                if (n > period * 2)
                    lowest = std::min (lowest, (double) windowPeak);
                windowPeak = 0.0f;
            }
        }
        check (fastest <= ape::GlidingDelay::maxSpeed + 1.0e-9 && std::abs (last - 0.010 * rate) < 1.0e-9,
               "Delay: se desliza como mucho al 4 % y llega exacto", fastest);
        check (lowest > 0.99, "Delay: deslizar media onda no vacía el bajo (amplitud mínima)", lowest);
    }

    // Auto: bajo = kick adelantado 5 ms e invertido -> 5 ms de retardo y polaridad invertida, como dos correcciones distintas.
    {
        const auto kickTrack = testsignals::make ("kick", rate, 6.0).audio;      // 8 golpes caben en 4,5 s
        const int lead = (int) std::lround (0.005 * rate);
        std::vector<float> early (kickTrack.size(), 0.0f);
        for (size_t n = 0; n + (size_t) lead < kickTrack.size(); ++n)
            early[n] = -0.7f * kickTrack[n + (size_t) lead];
        ape::AlignCapture raw, processed;
        raw.prepare (rate);
        processed.prepare (rate);
        raw.request();
        for (size_t n = 0; n < kickTrack.size() && ! raw.isReady(); ++n)
            raw.process (kickTrack[n], early[n]);
        const auto estimate = ape::estimateAlignment (raw, processed, 0.0, false);
        check (estimate.status == ape::AlignStatus::ok && estimate.timeDefined && std::abs (estimate.delayMs - 1000.0 * lead / rate) < 0.005 && estimate.invert
                   && estimate.predicted > 0.99 && raw.hitCount() == ape::AlignCapture::maxHits,
               "Auto: encuentra el retardo (5 ms) y la polaridad invertida", estimate.delayMs);
    }

    // Medidor de correlación: en fase +1, en contrafase -1.
    ape::CorrelationMeter meter;
    meter.prepare (rate);
    for (const float v : bass) meter.process (v, v);
    const float inPhase = meter.value();
    for (const float v : bass) meter.process (v, -v);
    check (inPhase > 0.99f && meter.value() < -0.99f, "medidor de correlación: +1 en fase y -1 en contrafase", meter.value());
}

void ringModTests (double rate)
{
    const auto bass = tone (1000.0, 0.5, rate, 2.0);
    const auto kick = tone (50.0, 0.25, rate, 2.0);
    auto params = neutral();
    params.interaction = ape::Interaction::ringMod;
    params.ringMod.amount = 1.0f;
    int latency = -1;
    const auto hard = run (rate, params, bass, &kick, &latency);

    const int from = (int) rate, to = (int) (1.9 * rate);
    float lowest = 1.0f, highest = 0.0f;
    double mean = 0.0;
    const int window = (int) (rate / 1000.0);          // un ciclo del tono de 1 kHz
    for (int n = from; n < to; n += window)
    {
        float peak = 0.0f;
        for (int k = 0; k < window; ++k)
            peak = std::max (peak, std::abs (hard[(size_t) (n + k)]));
        lowest = std::min (lowest, peak / 0.5f);
        highest = std::max (highest, peak / 0.5f);
    }
    for (int n = from; n < to; ++n)
        mean += hard[(size_t) n];
    check (latency == 0, "RingMod: sin latencia");
    check (lowest < 0.05f && highest > 0.85f, "RingMod Suave 0 %: el bajo cae a 0 y vuelve en cada semiciclo del kick", highest);
    check (std::abs (mean / (to - from)) < 1.0e-3, "RingMod: sin componente continua", mean / (to - from));

    params.ringMod.smooth = 1.0f;
    const auto smooth = run (rate, params, bass, &kick);
    float smoothHighest = 0.0f;
    for (int n = from; n < to; ++n)
        smoothHighest = std::max (smoothHighest, std::abs (smooth[(size_t) n]) / 0.5f);
    check (smoothHighest < 0.2f,"RingMod Suave 100 %: ducking continuo con la envolvente del kick", smoothHighest);

    params.ringMod.amount = 0.0f;
    const auto none = run (rate, params, bass, &kick);
    bool exact = true;
    for (size_t n = 0; n < bass.size(); ++n)
        exact = exact && none[n] == bass[n];
    check (exact, "RingMod Cantidad 0 %: señal intacta bit a bit");

    // Anillo real con bajo y kick de la misma frecuencia: el producto deja continua, que el filtro elimina.
    params.ringMod = { ape::RingModType::ring, 1.0f, 0.0f, 0.5f };
    const auto longKick = tone (50.0, 0.25, rate, 3.0);
    const auto ring = run (rate, params, tone (50.0, 0.5, rate, 3.0), &longKick);
    double ringMean = 0.0;
    for (int n = (int) (2.0 * rate); n < (int) (2.0 * rate) + (int) (rate / 50.0) * 20; ++n)
        ringMean += ring[(size_t) n];
    check (std::abs (ringMean / ((int) (rate / 50.0) * 20)) < 2.0e-3, "RingMod Anillo: sin componente continua", ringMean / ((int) (rate / 50.0) * 20));
    float ringPeak = 0.0f;
    for (const float v : ring)
        ringPeak = std::max (ringPeak, std::abs (v));
    check (ringPeak <= 0.55f, "RingMod Anillo: no genera picos por encima de la entrada", ringPeak);
}

double spectraCut (double rate, double mainHz, double kickHz, double kickLevel, float amount = 1.0f)
{
    auto params = neutral();
    params.interaction = ape::Interaction::spectra;
    params.spectra.amount = amount;
    const auto bass = tone (mainHz, 0.5, rate, 2.0);
    const auto kick = tone (kickHz, kickLevel, rate, 2.0);
    const auto out = run (rate, params, bass, &kick);
    const int from = (int) rate, to = from + (int) (std::floor (mainHz * 0.9) / mainHz * rate);
    return db (std::abs (component (out, mainHz, rate, from, to)) / 0.5);
}

void spectraTests (double rate)
{
    const double matched = spectraCut (rate, 55.0, 50.0, 0.5);
    const double octave = spectraCut (rate, 110.0, 50.0, 0.5);
    const double twoOctaves = spectraCut (rate, 220.0, 50.0, 0.5);
    const double far = spectraCut (rate, 1100.0, 50.0, 0.5);
    std::printf ("      Spectra 100 %%, kick 50 Hz: bajo a 55 Hz %.1f dB | 110 Hz %.1f dB | 220 Hz %.1f dB | 1100 Hz %.2f dB\n", matched, octave, twoOctaves, far);
    check (matched < -18.0 && matched > -30.0, "Spectra: corta donde coincide con el kick (dB)", matched);
    check (twoOctaves > -1.5 && far > -0.2, "Spectra: deja intacto lo que está lejos del kick (dB a dos octavas)", twoOctaves);

    const double quiet = spectraCut (rate, 55.0, 50.0, 0.01);
    check (std::abs (quiet - matched) < 0.5, "Spectra: la profundidad no depende del volumen del kick (diferencia en dB)", quiet - matched);
    const double half = spectraCut (rate, 55.0, 50.0, 0.5, 0.5f);
    check (std::abs (half - matched * 0.5) < 2.0, "Spectra: Cantidad 50 % da la mitad de corte (dB)", half);

    // Sidechain en silencio: el bajo pasa intacto. Y sin latencia.
    auto params = neutral();
    params.interaction = ape::Interaction::spectra;
    params.spectra.amount = 1.0f;
    const auto bass = tone (55.0, 0.5, rate, 1.0);
    const std::vector<float> silence (bass.size(), 0.0f);
    int latency = -1;
    const auto out = run (rate, params, bass, &silence, &latency);
    bool exact = true;
    for (size_t n = 0; n < bass.size(); ++n)
        exact = exact && out[n] == bass[n];
    check (exact && latency == 0, "Spectra: con el kick en silencio la señal pasa intacta, y sin latencia");

    // Recuperación tras un kick aislado: cuándo vuelve el bajo a -1 dB.
    const auto single = testsignals::make ("kick", rate, 3.0, 20.0).audio;       // un kick cada 3 s
    const auto ducked = run (rate, params, tone (55.0, 0.5, rate, 3.0), &single);
    const int cycle = (int) (rate / 55.0);
    double deepest = 0.0, recoveredMs = -1.0;
    for (int n = 0; n + cycle < (int) ducked.size(); n += cycle)
    {
        float peak = 0.0f;
        for (int k = 0; k < cycle; ++k)
            peak = std::max (peak, std::abs (ducked[(size_t) (n + k)]));
        const double level = db (peak / 0.5);
        deepest = std::min (deepest, level);
        if (deepest < -6.0 && level > -1.0 && recoveredMs < 0.0)
            recoveredMs = 1000.0 * n / rate;
    }
    std::printf ("      Spectra con un kick aislado: corte máximo %.1f dB, de vuelta a -1 dB a los %.0f ms\n", deepest, recoveredMs);
    check (deepest < -10.0 && recoveredMs > 0.0 && recoveredMs < 450.0, "Spectra: el bajo se recupera con la caída del kick (ms)", recoveredMs);
}

void multibandEngineTests (double rate)
{
    auto params = neutral();
    params.multiband = true;
    params.stages[0].on = true;
    params.stages[0].mix = 1.0f;                       // etapa 1 = graves
    std::vector<float> bass ((size_t) (2.0 * rate));
    for (size_t n = 0; n < bass.size(); ++n)
        bass[n] = (float) (0.4 * std::sin (twoPi * 40.0 * n / rate) + 0.4 * std::sin (twoPi * 4000.0 * n / rate));
    int latency = -1;
    const auto out = run (rate, params, bass, nullptr, &latency);

    const int beat = (int) (rate * 0.5);
    // Dentro del ducking de la etapa 1 (de 15 a 40 ms: un ciclo de 40 Hz). Lo que queda de 40 Hz es lo que se cuela
    // en la banda de medios, que no está atenuada: unos -32 dB con cruce a 100 Hz y 24 dB/oct.
    const int ducked = beat + (int) (0.015 * rate), length = (int) (0.025 * rate);
    const double lowDucked = db (std::abs (component (out, 40.0, rate, ducked, ducked + length)) / 0.4);
    const double highDucked = db (std::abs (component (out, 4000.0, rate, ducked, ducked + length)) / 0.4);
    std::printf ("      True Multiband con la etapa 1 abajo: 40 Hz a %.1f dB, 4 kHz a %.3f dB\n", lowDucked, highDucked);
    check (lowDucked < -25.0 && std::abs (highDucked) < 0.1 && latency == 0, "True Multiband: la etapa 1 atenúa los graves y no toca los agudos (dB en graves)", lowDucked);

    params.soloBand = 3;
    const auto solo = run (rate, params, bass, nullptr);
    const int open = beat + (int) (0.7 * beat);
    check (db (std::abs (component (solo, 40.0, rate, open, open + length)) / 0.4) < -60.0, "True Multiband: escuchar agudos deja fuera los graves");
}

struct AdaptiveOutcome { double mean, worst, levelChange; int corrections, latency; };

// Energía de kick + bajo mientras el bajo vuelve (del 10 al 50 % de cada negra), con Adaptive respecto a sin él.
AdaptiveOutcome adaptiveScenario (double rate, const std::vector<float>& bass, const std::vector<float>& kick, float lookaheadMs)
{
    const int beat = (int) (rate * 0.5);
    auto params = neutral();
    params.stages[0].on = true;
    params.stages[0].mix = 1.0f;                       // etapa 1 con la forma Clásica, en Sync
    const auto plain = run (rate, params, bass, &kick);

    params.interaction = ape::Interaction::adaptive;
    params.adaptiveLookaheadMs = lookaheadMs;
    int latency = 0;
    ape::Engine engine;
    const auto adapted = run (rate, params, bass, &kick, &latency, &engine);

    double gainSum = 0.0, worst = 1.0e9, levelChange = 0.0;
    int count = 0;
    for (int b = 4; b < 18; ++b)
    {
        double with = 0.0, without = 0.0, alone = 0.0, aloneOff = 0.0;
        for (int n = b * beat + beat / 10; n < b * beat + beat / 2; ++n)
        {
            const double k = kick[(size_t) n];
            with += std::pow (k + adapted[(size_t) (n + latency)], 2.0);
            without += std::pow (k + plain[(size_t) n], 2.0);
            alone += std::pow (adapted[(size_t) (n + latency)], 2.0);
            aloneOff += std::pow (plain[(size_t) n], 2.0);
        }
        const double gain = 10.0 * std::log10 (with / without);
        gainSum += gain;
        worst = std::min (worst, gain);
        levelChange = std::max (levelChange, std::abs (10.0 * std::log10 (alone / aloneOff)));
        ++count;
    }
    return { gainSum / count, worst, levelChange, engine.adaptiveCorrections(), latency };
}

void adaptiveTests (double rate)
{
    const double seconds = 10.0;
    const int frames = (int) (seconds * rate), beat = (int) (rate * 0.5);

    // Caso 1, con alineación bien definida: kick con cola afinada en 55 Hz y bajo en 55 Hz que entra con una fase
    // distinta en cada negra (como una nota que no está cuantizada al ciclo de su onda).
    std::vector<float> tonalKick ((size_t) frames, 0.0f), sameNote ((size_t) frames);
    uint32_t seed = 7;
    double offset = 0.0;
    for (int n = 0; n < frames; ++n)
    {
        if (n % beat == 0)
        {
            seed = seed * 1664525u + 1013904223u;
            offset = twoPi * (double) (seed >> 8) / 16777216.0;
        }
        const double t = (double) (n % beat) / rate;
        tonalKick[(size_t) n] = (float) (0.8 * std::sin (twoPi * 55.0 * t) * std::exp (-t / 0.15));
        sameNote[(size_t) n] = (float) (0.5 * std::sin (twoPi * 55.0 * t + offset));
    }
    const auto tonal = adaptiveScenario (rate, sameNote, tonalKick, 50.0f);
    std::printf ("      Adaptive, kick y bajo en 55 Hz con fase distinta en cada golpe (50 ms): %+.2f dB de media (peor golpe %+.2f dB), %d correcciones, nivel del bajo ±%.2f dB\n",
                 tonal.mean, tonal.worst, tonal.corrections, tonal.levelChange);
    check (tonal.latency == (int) std::lround (0.050 * rate), "Adaptive: latencia declarada = 50 ms", tonal.latency);
    check (tonal.mean > 1.0 && tonal.worst > -0.3, "Adaptive: misma nota con fase cambiante, la suma gana energía y ningún golpe empeora (dB de media)", tonal.mean);
    check (tonal.levelChange < 0.5, "Adaptive: no cambia el nivel del bajo (dB)", tonal.levelChange);
    for (const float lookahead : { 100.0f, 200.0f })
    {
        const auto longer = adaptiveScenario (rate, sameNote, tonalKick, lookahead);
        std::printf ("      Adaptive, misma prueba con %.0f ms: %+.2f dB de media (peor golpe %+.2f dB), %d correcciones\n", lookahead, longer.mean, longer.worst, longer.corrections);
        check (longer.mean > 1.0 && longer.worst > -0.3, "Adaptive: también con más anticipación (dB de media)", longer.mean);
    }

    // Caso 2, sin alineación estable: kick que barre de 160 a 50 Hz y bajo que cambia de nota. Las dos señales tienen
    // frecuencias distintas, así que su fase relativa gira sola; solo se exige que Adaptive no lo empeore.
    const double notes[] = { 55.0, 65.41, 73.42, 82.41 };
    std::vector<float> moving ((size_t) frames);
    double phase = 0.0;
    for (int n = 0; n < frames; ++n)
    {
        phase += twoPi * notes[(n / beat) % 4] / rate;
        moving[(size_t) n] = (float) (0.4 * std::sin (phase) + 0.2 * std::sin (2.0 * phase));
    }
    const auto sweep = testsignals::make ("kick", rate, seconds).audio;
    // Limitación conocida: con 50 ms el tramo analizado es corto, frecuencias distintas pueden parecer coherentes y algún
    // golpe se corrige mal (hasta -1,1 dB en ese golpe). Con 100 ms el efecto es neutro y con 200 ms no corrige nada.
    // Por eso la anticipación por defecto es 100 ms. Los límites fijan lo medido para detectar regresiones.
    for (const float lookahead : { 50.0f, 100.0f, 200.0f })
    {
        const auto outcome = adaptiveScenario (rate, moving, sweep, lookahead);
        std::printf ("      Adaptive, kick de barrido y bajo que cambia de nota (%.0f ms): %+.2f dB de media (peor golpe %+.2f dB), %d correcciones\n",
                     lookahead, outcome.mean, outcome.worst, outcome.corrections);
        check (outcome.mean > (lookahead < 75.0f ? -0.5 : lookahead < 150.0f ? -0.1 : -0.01), "Adaptive: con frecuencias distintas apenas cambia la suma de media (dB)", outcome.mean);
    }
}
}

int main()
{
    for (const double rate : { 44100.0, 48000.0, 88200.0, 96000.0 })
    {
        std::printf ("--- %.0f Hz\n", rate);
        crossoverTests (rate);
        hilbertTests (rate);
        alignmentTests (rate);
        ringModTests (rate);
        spectraTests (rate);
        multibandEngineTests (rate);
        adaptiveTests (rate);
    }
    std::printf ("\n%s (%d fallos)\n", failures == 0 ? "TODO CORRECTO" : "HAY FALLOS", failures);
    return failures == 0 ? 0 : 1;
}
