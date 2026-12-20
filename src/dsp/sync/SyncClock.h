// Reloj musical: da la fase del ciclo de cada etapa en cada muestra, anclada a la posición del DAW.
#pragma once

#include <cmath>

namespace ape
{
/** Lo que el plugin sabe del transporte al empezar un bloque. */
struct TransportInfo
{
    double bpm = 120.0;
    double ppq = 0.0;        // posición en negras al inicio del bloque
    bool hasPpq = false;
    bool playing = false;
};

class SyncClock
{
public:
    void prepare (double newSampleRate) noexcept
    {
        sampleRate = newSampleRate;
        freePpq = 0.0;
    }

    /** Llamar una vez por bloque. Con el transporte en marcha se sigue la posición del DAW (así un cambio
        de tempo o un salto se corrigen en el bloque siguiente); parado, el reloj corre libre. */
    void beginBlock (const TransportInfo& transport) noexcept
    {
        ppqPerSample = transport.bpm / (60.0 * sampleRate);
        if (transport.playing && transport.hasPpq)
            freePpq = transport.ppq;
    }

    /** Fase [0, 1) de un ciclo de `beatsPerCycle` negras en la muestra `offset` del bloque. */
    double phaseAt (int offset, double beatsPerCycle, double position = 0.0) const noexcept
    {
        const double cycles = (freePpq + ppqPerSample * (double) offset) / beatsPerCycle - position;
        return cycles - std::floor (cycles);
    }

    /** Posición en negras de la muestra `offset` del bloque. */
    double ppqAt (int offset) const noexcept { return freePpq + ppqPerSample * (double) offset; }

    void endBlock (int numSamples) noexcept { freePpq += ppqPerSample * (double) numSamples; }

private:
    double sampleRate = 48000.0;
    double ppqPerSample = 0.0;
    double freePpq = 0.0;
};
}
