// True Multiband: divide la señal en graves, medios y agudos con dos cruces, sin latencia.
//
//  6 dB/oct : primer orden y resta. La suma de las bandas es exactamente la entrada (también en fase).
// 12/24/48  : Linkwitz-Riley de orden 2, 4 y 8. Cada banda está a -6 dB en el cruce y la suma tiene módulo plano;
//             la fase gira (pasa-todo). Los graves pasan además por el pasa-todo del segundo cruce para que las
//             tres bandas sigan en fase entre sí.
#pragma once

#include "../core/Biquad.h"

#include <array>

namespace ape
{
enum class CrossoverSlope { db6 = 0, db12, db24, db48 };

/** Un cruce: reparte la entrada en una parte baja y otra alta. */
class SplitFilter
{
public:
    void reset() noexcept
    {
        for (auto& s : low) s.reset();
        for (auto& s : high) s.reset();
    }

    void set (double sampleRate, double hz, CrossoverSlope newSlope) noexcept
    {
        slope = newSlope;
        static constexpr double q4[2] = { 0.54119610014619698, 1.30656296487637653 };   // Butterworth de orden 4
        switch (slope)
        {
            case CrossoverSlope::db6:
                sections = 1;
                low[0].setLowPass1 (sampleRate, hz);
                break;
            case CrossoverSlope::db12:
                sections = 2;
                for (int i = 0; i < 2; ++i) { low[i].setLowPass1 (sampleRate, hz); high[i].setHighPass1 (sampleRate, hz); }
                break;
            case CrossoverSlope::db24:
                sections = 2;
                for (int i = 0; i < 2; ++i) { low[i].setLowPass2 (sampleRate, hz); high[i].setHighPass2 (sampleRate, hz); }
                break;
            case CrossoverSlope::db48:
                sections = 4;
                for (int i = 0; i < 4; ++i) { low[i].setLowPass2 (sampleRate, hz, q4[i % 2]); high[i].setHighPass2 (sampleRate, hz, q4[i % 2]); }
                break;
        }
    }

    void process (double x, double& lowOut, double& highOut) noexcept
    {
        double lo = x;
        for (int i = 0; i < sections; ++i)
            lo = low[(size_t) i].process (lo);

        if (slope == CrossoverSlope::db6)
        {
            lowOut = lo;
            highOut = x - lo;
            return;
        }

        double hi = x;
        for (int i = 0; i < sections; ++i)
            hi = high[(size_t) i].process (hi);
        lowOut = lo;
        highOut = slope == CrossoverSlope::db12 ? -hi : hi;     // en orden 2 la parte alta va invertida para que la suma no cancele
    }

private:
    std::array<Biquad, 4> low, high;
    CrossoverSlope slope = CrossoverSlope::db24;
    int sections = 2;
};

/** Las tres bandas de un canal. */
class ThreeBandSplitter
{
public:
    void prepare (double newSampleRate) noexcept
    {
        sampleRate = newSampleRate;
        first.reset();
        second.reset();
        compensation.reset();
        currentLow = currentHigh = -1.0;
    }

    /** Una vez por bloque. Los cruces se acercan a su destino poco a poco para que moverlos no haga ruido. */
    void setCrossovers (double lowHz, double highHz, CrossoverSlope slope) noexcept
    {
        highHz = std::max (highHz, lowHz * 1.2599);                    // nunca más cerca que un tercio de octava
        const bool first_ = currentLow < 0.0 || slope != currentSlope;
        const double nextLow = first_ ? lowHz : currentLow * std::pow (lowHz / currentLow, 0.35);
        const double nextHigh = first_ ? highHz : currentHigh * std::pow (highHz / currentHigh, 0.35);
        if (! first_ && std::abs (nextLow / currentLow - 1.0) < 1.0e-5 && std::abs (nextHigh / currentHigh - 1.0) < 1.0e-5)
            return;

        if (slope != currentSlope)
        {
            first.reset();
            second.reset();
            compensation.reset();
        }
        currentLow = nextLow;
        currentHigh = nextHigh;
        currentSlope = slope;
        first.set (sampleRate, currentLow, slope);
        second.set (sampleRate, currentHigh, slope);
        compensation.set (sampleRate, currentHigh, slope);
    }

    void process (double x, double& lowBand, double& midBand, double& highBand) noexcept
    {
        double lowRaw, rest, compLow, compHigh;
        first.process (x, lowRaw, rest);
        second.process (rest, midBand, highBand);
        compensation.process (lowRaw, compLow, compHigh);
        lowBand = compLow + compHigh;
    }

private:
    double sampleRate = 48000.0, currentLow = -1.0, currentHigh = -1.0;
    CrossoverSlope currentSlope = CrossoverSlope::db24;
    SplitFilter first, second, compensation;
};
}
