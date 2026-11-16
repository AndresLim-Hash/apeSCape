// Una etapa de ducking: convierte la posición en el ciclo en una ganancia, muestra a muestra.
// Dos formas de recorrer el ciclo: en bucle siguiendo el reloj (Sync) o una vez por disparo (MIDI y Audio).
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
        running = false;
        heldNotes = 0;
    }

    /** Sync: ganancia para la fase del reloj. mix: 0 = sin efecto, 1 = la forma completa. */
    float processSync (const ShapeTable& table, double clockPhase, float mix, float curve) noexcept
    {
        running = false;
        return slew.process (1.0f - mix * (1.0f - table.at (warpPhase (clockPhase, curve))));
    }

    /** Empieza un ciclo. depth escala la profundidad de este disparo (velocity o fuerza del golpe);
        startDelay, en ciclos, retrasa el comienzo. */
    void trigger (float depth, double startDelay) noexcept
    {
        running = true;
        phase = -std::max (0.0, startDelay);
        triggerDepth = depth;
    }

    /** Ganancia que tendrá un ciclo disparado dentro de `samplesAhead` muestras si nada lo interrumpe (sin el suavizado). */
    float peekTriggered (const ShapeTable& table, double phaseIncrement, int samplesAhead, float mix, float curve) const noexcept
    {
        const double future = phase + phaseIncrement * (double) samplesAhead;
        if (! running || future < 0.0 || future >= 1.0)
            return 1.0f;
        return 1.0f - mix * triggerDepth * (1.0f - table.at (warpPhase (future, curve)));
    }

    void noteOn() noexcept { ++heldNotes; }
    void noteOff() noexcept { heldNotes = std::max (0, heldNotes - 1); }
    void allNotesOff() noexcept { heldNotes = 0; }

    /** MIDI y Audio: avanza el ciclo en curso `phaseIncrement` y da su ganancia. Sin ciclo en curso, reposo en 1.
        hold: mientras haya una nota pulsada, el ciclo espera en el punto más bajo de la forma. */
    float processTriggered (const ShapeTable& table, double phaseIncrement, float mix, float curve, bool hold) noexcept
    {
        float shaped = 1.0f;
        if (running)
        {
            if (phase >= 0.0)
                shaped = table.at (warpPhase (phase, curve));

            const bool waiting = hold && heldNotes > 0 && warpPhase (std::max (phase, 0.0), curve) >= (double) table.holdPhase;
            if (! waiting)
                phase += phaseIncrement;
            if (phase >= 1.0)
                running = false;
        }
        return slew.process (1.0f - mix * triggerDepth * (1.0f - shaped));
    }

private:
    GainSlew slew;
    double phase = 0.0;
    float triggerDepth = 1.0f;
    int heldNotes = 0;
    bool running = false;
};
}
