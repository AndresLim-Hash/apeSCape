// Pruebas de la Fase 8: Mono Maker, anchura, destino Mid/Side, mezcla, Ceiling y medidores. Sin framework.
#include "../src/dsp/Engine.h"
#include "TestSignals.h"

#include <complex>
#include <cstdio>
#include <vector>

namespace
{
int failures = 0;
using testsignals::twoPi;
using Stereo = std::array<std::vector<float>, 2>;

void check (bool ok, const char* what, double value = 0.0)
{
    std::printf ("[%s] %s (%g)\n", ok ? "PASS" : "FAIL", what, value);
    failures += ok ? 0 : 1;
}

double db (double x) { return 20.0 * std::log10 (std::max (std::abs (x), 1.0e-12)); }

std::complex<double> component (const std::vector<float>& x, double f, double rate, int from, int to)
{
    std::complex<double> sum = 0.0;
    for (int n = from; n < to; ++n)
        sum += (double) x[(size_t) n] * std::exp (std::complex<double> (0.0, -twoPi * f * n / rate));
    return 2.0 * sum / (double) (to - from);
}

std::vector<float> tone (double f, double amp, double rate, double seconds, double phase = 0.0)
{
    std::vector<float> out ((size_t) (seconds * rate));
    for (size_t n = 0; n < out.size(); ++n)
        out[n] = (float) (amp * std::sin (twoPi * f * (double) n / rate + phase));
    return out;
}

// Pasa una señal estéreo por el motor (transporte a 120 BPM). Devuelve la salida; latency recibe la latencia declarada.
Stereo run (double rate, const ape::EngineParams& params, Stereo io, int* latency = nullptr, ape::MeterReadings* meters = nullptr, bool truePeak = false)
{
    ape::Engine engine;
    engine.prepare (rate, 256);
    engine.requestTruePeak (truePeak);
    if (latency != nullptr)
        *latency = engine.latencySamples (params);
    const int frames = (int) io[0].size();
    for (int start = 0; start < frames; start += 256)
    {
        const int n = std::min (256, frames - start);
        float* channels[2] = { io[0].data() + start, io[1].data() + start };
        ape::TransportInfo transport { 120.0, (double) start / rate * 2.0, true, true };
        engine.process (channels, 2, nullptr, 0, n, transport, params);
    }
    if (meters != nullptr)
        *meters = engine.meters();
    return io;
}

float peakOf (const std::vector<float>& x, int from = 0)
{
    float peak = 0.0f;
    for (size_t n = (size_t) from; n < x.size(); ++n)
        peak = std::max (peak, std::abs (x[n]));
    return peak;
}

void monoMakerTests (double rate)
{
    const char* names[] = { "6", "12", "24" };
    const double atCutoff[] = { -3.01, -3.01, -6.02 };
    for (int slope = 0; slope < 3; ++slope)
    {
        ape::EngineParams params;
        params.stereo.monoMaker = true;
        params.stereo.monoSlope = slope;
        double worstMono = 0.0, sideAtCut = 0.0, sideLow = 0.0, sideHigh = 0.0;
        for (const double f : { 30.0, 120.0, 480.0, 2000.0 })
        {
            // Señal solo por la izquierda: Mid y Side valen lo mismo, la mitad de la señal.
            const auto out = run (rate, params, { tone (f, 0.5, rate, 1.5), std::vector<float> ((size_t) (1.5 * rate), 0.0f) });
            const int from = (int) (0.75 * rate), to = from + (int) (std::floor (f * 0.5) / f * rate);
            const auto l = component (out[0], f, rate, from, to), r = component (out[1], f, rate, from, to);
            worstMono = std::max (worstMono, std::abs (db (std::abs (l + r) / 0.5)));
            const double side = db (std::abs (l - r) / 0.5);
            if (f == 30.0) sideLow = side;
            if (f == 120.0) sideAtCut = side;
            if (f == 2000.0) sideHigh = side;
        }
        char label[200];
        std::snprintf (label, sizeof label, "Mono Maker %s dB/oct a 120 Hz: suma a mono intacta (±%.5f dB), Side a %.2f dB en el corte, %.1f dB a 30 Hz, %.3f dB a 2 kHz",
                       names[slope], worstMono, sideAtCut, sideLow, sideHigh);
        check (worstMono < 0.001 && std::abs (sideAtCut - atCutoff[slope]) < 0.2 && sideLow < -11.0 - 11.0 * slope && std::abs (sideHigh) < 0.05, label);
    }

    ape::EngineParams narrow;
    narrow.stereo.width = 0.0f;
    const auto mono = run (rate, narrow, { tone (440.0, 0.5, rate, 0.5), tone (300.0, 0.3, rate, 0.5) });
    float difference = 0.0f;
    for (size_t n = (size_t) (0.25 * rate); n < mono[0].size(); ++n)
        difference = std::max (difference, std::abs (mono[0][n] - mono[1][n]));
    check (difference < 1.0e-6f, "Anchura 0 %: los dos canales quedan iguales", difference);

    ape::EngineParams wide;
    wide.stereo.width = 2.0f;
    const auto doubled = run (rate, wide, { tone (440.0, 0.25, rate, 0.5), tone (440.0, -0.25, rate, 0.5) });   // señal solo de Side
    check (std::abs (peakOf (doubled[0], (int) (0.25 * rate)) - 0.5f) < 1.0e-3f, "Anchura 200 %: el Side sale al doble", peakOf (doubled[0], (int) (0.25 * rate)));
}

void ceilingTests (double rate)
{
    const auto loud = tone (1000.0, 2.0, rate, 2.0);          // +6 dB sobre el techo
    const auto quiet = tone (1000.0, 0.5, rate, 1.0);
    const int from = (int) rate, cycles = (int) (0.5 * rate);

    // --- Clip duro y clip suave, sin sobremuestreo
    for (const auto mode : { ape::CeilingMode::hardClip, ape::CeilingMode::softClip })
    {
        const bool soft = mode == ape::CeilingMode::softClip;
        ape::EngineParams params;
        params.ceiling.mode = mode;
        int latency = -1;
        const auto clipped = run (rate, params, { loud, loud }, &latency);
        const auto passed = run (rate, params, { quiet, quiet });
        bool exact = true;
        for (size_t n = 0; n < quiet.size(); ++n)
            exact = exact && passed[0][n] == quiet[n];
        check (peakOf (clipped[0]) <= 1.0f && latency == 0, soft ? "Clip suave: nunca supera el techo y no tiene latencia" : "Clip duro: nunca supera el techo y no tiene latencia", peakOf (clipped[0]));
        check (exact, soft ? "Clip suave: intacto por debajo de la rodilla" : "Clip duro: intacto por debajo del techo");

        params.ceiling.ceilingDb = -6.0f;
        check (std::abs (peakOf (run (rate, params, { loud, loud })[0]) - 0.5012f) < (soft ? 0.01f : 1.0e-4f), "techo a -6 dB: la salida llega a 0,501", peakOf (run (rate, params, { loud, loud })[0]));
    }

    // Clip suave: la curva es continua (sin escalón al entrar en la rodilla).
    {
        ape::EngineParams params;
        params.ceiling.mode = ape::CeilingMode::softClip;
        std::vector<float> ramp ((size_t) rate);
        for (size_t n = 0; n < ramp.size(); ++n)
            ramp[n] = 2.0f * (float) n / (float) ramp.size();
        const auto curve = run (rate, params, { ramp, ramp })[0];
        float worstStep = 0.0f;
        bool monotonic = true;
        for (size_t n = 1; n < curve.size(); ++n)
        {
            worstStep = std::max (worstStep, curve[n] - curve[n - 1]);
            monotonic = monotonic && curve[n] >= curve[n - 1];
        }
        check (monotonic && worstStep <= 2.0f / (float) rate * 1.01f, "Clip suave: curva continua, creciente y de pendiente nunca mayor que 1", worstStep);
    }

    // --- Sobremuestreo: aliasing de un tono de 5 kHz a +6 dB, con y sin él
    const auto bright = tone (5000.0, 2.0, rate, 2.0);
    double aliasing[2] = {};
    for (int os = 0; os < 2; ++os)
    {
        ape::EngineParams params;
        params.ceiling.mode = ape::CeilingMode::hardClip;
        params.ceiling.oversample = os == 1;
        int latency = 0;
        const auto out = run (rate, params, { bright, bright }, &latency)[0];
        // Energía total menos la de la fundamental y sus armónicos por debajo de Nyquist = aliasing.
        double total = 0.0, harmonic = 0.0;
        const int to = from + (int) (rate / 5000.0 * 2000.0 + 0.5);
        for (int n = from; n < to; ++n)
            total += (double) out[(size_t) n] * out[(size_t) n];
        total = 2.0 * total / (to - from);
        for (int k = 1; 5000.0 * k < rate * 0.5; ++k)
            harmonic += std::norm (component (out, 5000.0 * k, rate, from, to));
        aliasing[os] = 10.0 * std::log10 (std::max (total - harmonic, 1.0e-20) / std::norm (component (out, 5000.0, rate, from, to)));
        if (os == 1)
        {
            std::printf ("      Clip duro con x4: pico de salida %.4f\n", peakOf (out));
            check (latency == 32 && peakOf (out) <= 1.0f, "Clip con sobremuestreo: 32 muestras de latencia y nunca supera el techo", latency);
            std::vector<float> impulse ((size_t) rate, 0.0f);
            impulse[1000] = 0.5f;
            const auto delayed = run (rate, params, { impulse, impulse })[0];
            int peak = 0;
            for (int n = 0; n < (int) delayed.size(); ++n)
                if (std::abs (delayed[(size_t) n]) > std::abs (delayed[(size_t) peak]))
                    peak = n;
            check (peak - 1000 == 32, "Clip con sobremuestreo: retardo medido = latencia declarada", peak - 1000);

            double worstRipple = 0.0;
            for (const double f : { 50.0, 1000.0, 8000.0, 15000.0 })
            {
                const auto flat = run (rate, params, { tone (f, 0.5, rate, 1.0), tone (f, 0.5, rate, 1.0) })[0];
                const int a = (int) (0.5 * rate), b = a + (int) (std::floor (f * 0.25) / f * rate);
                worstRipple = std::max (worstRipple, std::abs (db (std::abs (component (flat, f, rate, a, b)) / 0.5)));
            }
            check (worstRipple < 0.1, "Clip con sobremuestreo: respuesta plana hasta 15 kHz por debajo del techo (dB)", worstRipple);
        }
    }
    std::printf ("      Clip duro, 5 kHz a +6 dB: aliasing %.1f dB sin sobremuestreo, %.1f dB con x4\n", aliasing[0], aliasing[1]);
    check (aliasing[1] < aliasing[0] - 15.0, "el sobremuestreo x4 reduce el aliasing al menos 15 dB", aliasing[0] - aliasing[1]);

    // --- Limitador
    {
        ape::EngineParams params;
        params.ceiling.mode = ape::CeilingMode::limiter;
        int latency = -1;
        const auto limited = run (rate, params, { loud, loud }, &latency)[0];
        const int look = (int) std::lround (0.003 * rate);
        check (latency == look && peakOf (limited) <= 1.0f, "Limitador: latencia = anticipación (3 ms) y nunca supera el techo", peakOf (limited));

        // Distorsión en régimen estable: energía fuera de la fundamental.
        const int to = from + cycles;
        double total = 0.0;
        for (int n = from; n < to; ++n)
            total += (double) limited[(size_t) n] * limited[(size_t) n];
        const double fundamental = std::norm (component (limited, 1000.0, rate, from, to));
        const double thd = 100.0 * std::sqrt (std::max (2.0 * total / (to - from) - fundamental, 0.0) / fundamental);
        check (thd < 0.05 && std::abs (std::sqrt (fundamental) - 1.0) < 0.01, "Limitador: tono a +6 dB sale a nivel de techo y sin distorsión (THD %)", thd);

        // Ráfaga: +6 dB durante 0,5 s y luego -12 dB. Ni un pico por encima, y recuperación.
        std::vector<float> burst ((size_t) (3.0 * rate));
        for (size_t n = 0; n < burst.size(); ++n)
        {
            const double t = (double) n / rate;
            burst[n] = (float) ((t >= 0.5 && t < 1.0 ? 2.0 : 0.25) * std::sin (twoPi * 1000.0 * t));
        }
        const auto shaped = run (rate, params, { burst, burst })[0];
        const int cycle = (int) (rate / 1000.0), end = (int) rate + latency;
        double minus1 = -1.0;
        for (int n = end + cycle; n + cycle < (int) shaped.size() && minus1 < 0.0; n += cycle)
        {
            float peak = 0.0f;
            for (int k = 0; k < cycle; ++k)
                peak = std::max (peak, std::abs (shaped[(size_t) (n + k)]));
            if (db (peak / 0.25) > -1.0)
                minus1 = 1000.0 * (n - end) / rate;
        }
        std::printf ("      Limitador, ráfaga a +6 dB: pico máximo %.4f, recupera hasta -1 dB en %.0f ms\n", peakOf (shaped), minus1);
        check (peakOf (shaped) <= 1.0f && minus1 > 20.0 && minus1 < 400.0, "Limitador: ráfaga sin sobrepico y con recuperación", minus1);

        // Ruido con picos: nunca por encima del techo, con cualquier anticipación (incluida 0).
        std::vector<float> noise ((size_t) rate);
        uint32_t seed = 99;
        for (auto& v : noise)
        {
            seed = seed * 1664525u + 1013904223u;
            const float r = (float) (seed >> 8) / 8388608.0f - 1.0f;
            v = 3.0f * r * r * r;
        }
        float worst = 0.0f;
        for (const float lookMs : { 0.0f, 1.0f, 5.0f })
        {
            params.ceiling.lookaheadMs = lookMs;
            worst = std::max (worst, peakOf (run (rate, params, { noise, noise })[0]));
        }
        check (worst <= 1.0f, "Limitador: ruido con picos, nunca supera el techo con 0, 1 y 5 ms de anticipación", worst);

        // Por debajo del techo no toca nada: la salida es la entrada retrasada.
        params.ceiling.lookaheadMs = 3.0f;
        const auto passed = run (rate, params, { quiet, quiet })[0];
        float difference = 0.0f;
        for (size_t n = (size_t) look; n < quiet.size(); ++n)
            difference = std::max (difference, std::abs (passed[n] - quiet[n - (size_t) look]));
        check (difference < 1.0e-6f, "Limitador: por debajo del techo la señal pasa intacta (retrasada)", difference);
    }
}

void routingTests (double rate)
{
    const int beat = (int) (rate * 0.5), ducked = beat + (int) (0.05 * beat);      // la etapa 1 (Clásica) está abajo

    // Ducking solo sobre el Mid: una señal de Side puro (L = -R) no se atenúa; una de Mid puro (L = R) sí.
    ape::EngineParams params;
    params.stages[0].on = true;
    params.stages[0].mix = 1.0f;
    params.duckTarget = ape::DuckTarget::mid;
    const auto dc = std::vector<float> ((size_t) (2.0 * rate), 0.5f);
    auto negative = dc;
    for (auto& v : negative)
        v = -v;
    const auto sideOnly = run (rate, params, { dc, negative });
    const auto midOnly = run (rate, params, { dc, dc });
    check (std::abs (sideOnly[0][(size_t) ducked] - 0.5f) < 1.0e-5f && std::abs (midOnly[0][(size_t) ducked]) < 1.0e-4f,
           "Ducking solo sobre el Mid: el Side pasa intacto y el Mid se atenúa", sideOnly[0][(size_t) ducked]);

    params.duckTarget = ape::DuckTarget::side;
    const auto sideDucked = run (rate, params, { dc, negative });
    const auto midKept = run (rate, params, { dc, dc });
    check (std::abs (sideDucked[0][(size_t) ducked]) < 1.0e-4f && std::abs (midKept[0][(size_t) ducked] - 0.5f) < 1.0e-5f,
           "Ducking solo sobre el Side: el Mid pasa intacto y el Side se atenúa", midKept[0][(size_t) ducked]);

    // Mezcla al 50 %: mitad original, mitad procesada.
    params.duckTarget = ape::DuckTarget::stereo;
    params.mix = 0.5f;
    check (std::abs (run (rate, params, { dc, dc })[0][(size_t) ducked] - 0.25f) < 1.0e-4f, "Mezcla 50 %: en el fondo del ducking queda la mitad de la señal");

    // Con latencia (Adaptive, 100 ms) la señal original de la mezcla sale alineada con la procesada. Con Adaptive las dos pasan
    // por la red de fase (sin giro si no hay kick): la mezcla al 50 % es exactamente la procesada, sin filtro de peine, y el
    // impulso sale en su sitio (retrasado lo que se declara).
    ape::EngineParams delayed;
    delayed.interaction = ape::Interaction::adaptive;
    std::vector<float> impulse ((size_t) rate, 0.0f);
    impulse[1000] = 1.0f;
    int latency = 0;
    const auto wet = run (rate, delayed, { impulse, impulse }, &latency)[0];
    delayed.mix = 0.5f;
    const auto mixed = run (rate, delayed, { impulse, impulse })[0];
    double worst = 0.0;
    size_t peak = 0;
    for (size_t n = 0; n < mixed.size(); ++n)
    {
        worst = std::max (worst, (double) std::abs (mixed[n] - wet[n]));
        if (std::abs (mixed[n]) > std::abs (mixed[peak]))
            peak = n;
    }
    check (worst < 1.0e-5 && peak >= (size_t) (1000 + latency) && peak < (size_t) (1000 + latency) + 48,
           "Mezcla con latencia: original y procesada salen alineadas (sin filtro de peine)", worst);

    // Nivel de salida.
    ape::EngineParams gain;
    gain.outputGainDb = -6.0f;
    check (std::abs (run (rate, gain, { dc, dc })[0].back() - 0.2506f) < 1.0e-3f, "Nivel de salida -6 dB", run (rate, gain, { dc, dc })[0].back());

    // Todo en neutro: bit a bit.
    ape::EngineParams neutral;
    const auto music = tone (220.0, 0.7, rate, 0.5);
    const auto untouched = run (rate, neutral, { music, dc });
    bool exact = true;
    for (size_t n = 0; n < music.size(); ++n)
        exact = exact && untouched[0][n] == music[n] && untouched[1][n] == dc[n];
    check (exact, "salida en neutro: los dos canales pasan intactos bit a bit");
}

void meterTests (double rate)
{
    // Tono a fs/4 con fase de 45 grados: las muestras caen en ±0,707 del pico real.
    ape::EngineParams params;
    ape::MeterReadings meters;
    const auto between = tone (rate / 4.0, 1.0, rate, 1.0, ape::pi / 4.0);
    run (rate, params, { between, between }, nullptr, &meters, true);
    std::printf ("      tono a fs/4: pico de muestra %.3f, pico real %.3f\n", meters.outputPeak, meters.outputTruePeak);
    check (std::abs (meters.outputPeak - 0.707f) < 0.01f && std::abs (meters.outputTruePeak - 1.0f) < 0.02f, "Medidor: el pico real ve lo que hay entre muestras", meters.outputTruePeak);

    params.ceiling.mode = ape::CeilingMode::hardClip;
    const auto loud = tone (1000.0, 2.0, rate, 0.2);
    run (rate, params, { loud, loud }, nullptr, &meters);
    check (meters.ceilingReductionDb < -5.5f && meters.ceilingReductionDb > -6.5f, "Indicador del Ceiling: marca la reducción aplicada (dB)", meters.ceilingReductionDb);
}
}

int main()
{
    for (const double rate : { 44100.0, 48000.0, 88200.0, 96000.0 })
    {
        std::printf ("--- %.0f Hz\n", rate);
        monoMakerTests (rate);
        ceilingTests (rate);
        routingTests (rate);
        meterTests (rate);
    }
    std::printf ("\n%s (%d fallos)\n", failures == 0 ? "TODO CORRECTO" : "HAY FALLOS", failures);
    return failures == 0 ? 0 : 1;
}
