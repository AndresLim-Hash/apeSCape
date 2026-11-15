// Una etapa de ducking: convierte la fase del ciclo en una ganancia, muestra a muestra.
// Sin dependencias del framework y sin reservas de memoria.
#pragma once

#include "../envelope/Shape.h"

namespace ape
{
/** Limita la velocidad de cambio de la ganancia para que un salto de la forma (o de un parámetro)
    nunca sea una discontinuidad en el audio. No añade latencia. */
class GainSlew
{
public:
    void prepare (double sampleRate, double fullScaleMs = 1.0) noexcept
    {
        maxStep = (float) (1000.0 / (fullScaleMs * sampleRate));
    }

    void reset (float value) noexcept { current = value; }

    float process (float target) noexcept
    {
        current += std::clamp (target - current, -maxStep, maxStep);
        return current;
    }

private:
    float maxStep = 1.0f;
    float current = 1.0f;
};

class StageEngine
{
public:
    void prepare (double sampleRate) noexcept
    {
        slew.prepare (sampleRate);
        slew.reset (1.0f);
    }

    /** Ganancia de la etapa para la fase dada. mix: 0 = sin efecto, 1 = la forma completa. */
    float process (const ShapeTable& table, double phase, float mix) noexcept
    {
        const float shaped = table.at (phase);
        return slew.process (1.0f - mix * (1.0f - shaped));
    }

private:
    GainSlew slew;
};
}
