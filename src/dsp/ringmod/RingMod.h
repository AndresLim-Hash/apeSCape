// RingMod: el kick modula la amplitud del bajo, muestra a muestra. Sin latencia.
//
//  Amplitud : ganancia = 1 - k * m, donde m va del valor absoluto del kick (Suave 0 %: el bajo vuelve en cada
//             semiciclo del kick) a su envolvente (Suave 100 %: ducking continuo). Nunca supera 1.
//  Anillo   : modulación en anillo real, bajo * kick, mezclada con el bajo según Cantidad. Como el producto de dos
//             señales de frecuencia parecida deja una componente continua, la salida pasa por un filtro de 5 Hz.
#pragma once

#include "../core/Biquad.h"

namespace ape
{
enum class RingModType { amplitude = 0, ring };

struct RingModParams
{
    RingModType type = RingModType::amplitude;
    float amount = 0.0f;         // 0..1
    float smooth = 0.0f;         // 0..1
    float sensitivity = 0.5f;    // 0..1: cuánto reacciona a un kick flojo
};

class RingMod
{
public:
    void prepare (double sampleRate) noexcept
    {
        releaseCoef = (float) std::exp (-1.0 / (0.060 * sampleRate));
        gainCoef = (float) (1.0 - std::exp (-1.0 / (0.00012 * sampleRate)));    // redondea las esquinas de |kick|: menos aliasing
        for (auto& f : dcBlock)
        {
            f.setHighPass1 (sampleRate, 5.0);
            f.reset();
        }
        envelope = 0.0f;
        modulator = 1.0f;
    }

    /** Una vez por muestra, antes de processSample de cada canal. */
    void setModulator (float kick, const RingModParams& p) noexcept
    {
        const float level = std::abs (kick);
        envelope = level > envelope ? level : envelope * releaseCoef;

        // Con Cantidad y sensibilidad al máximo, un kick a 1/8 de escala ya cancela el bajo; con sensibilidad media, a 1/4.
        const float drive = 2.0f * std::exp2 (2.0f * p.sensitivity) * p.amount * p.amount;
        if (p.type == RingModType::amplitude)
        {
            const float m = level + p.smooth * (envelope - level);
            modulator += gainCoef * (std::clamp (1.0f - drive * m, 0.0f, 1.0f) - modulator);
        }
        else
        {
            const float carrier = std::clamp (drive * (kick + p.smooth * (envelope - kick)), -1.0f, 1.0f);
            modulator += gainCoef * ((1.0f - p.amount) + p.amount * carrier - modulator);
        }
        useDcBlock = p.type == RingModType::ring;
    }

    float processSample (float bass, int channel) noexcept
    {
        const float out = bass * modulator;
        return useDcBlock ? (float) dcBlock[(size_t) channel].process (out) : out;
    }

    void reset() noexcept { modulator = 1.0f; envelope = 0.0f; }

private:
    float releaseCoef = 0.0f, gainCoef = 1.0f, envelope = 0.0f, modulator = 1.0f;
    bool useDcBlock = false;
    Biquad dcBlock[2];
};
}
