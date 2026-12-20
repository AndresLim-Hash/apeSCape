// Aprender (dentro de Adaptive): lo que se sabe de cada golpe de un bucle de 4 u 8 compases, para decidir el giro de fase
// del bajo sabiendo cómo sigue el golpe entero (no solo lo que se ve en la anticipación).
//
// Por cada golpe aprendido se guarda, en su posición musical (negras dentro del bucle):
//   w      = suma (kick · bajo, ponderada por lo que va a sonar) del cuerpo del golpe (250 ms desde el fondo del ducking),
//            expresada respecto a la fase que se ve en la segunda mitad de la ventana de anticipación (girada para que lo
//            visto tenga fase 0 y normalizada). Su módulo es la coherencia que puede alcanzar un giro constante en ese
//            tramo; su fase, lo que hay que girar respecto a lo visto. Así sirve aunque el oscilador del bajo empiece cada
//            vez en otra fase.
//   turn, spread, seen = huella de lo que se ve en la ventana: cuánto gira la fase de un cuarto al siguiente y del
//            segundo al último (la nota del bajo respecto a la del kick: con 0,6 Hz de diferencia ya no coinciden) y cuánto
//            suman. Si al reproducir no coincide, ese golpe no es el aprendido (otra sección, otra nota) y Adaptive decide
//            como siempre.
#pragma once

#include <array>
#include <atomic>
#include <complex>
#include <memory>

namespace ape
{
struct LearnedHit
{
    double position = 0.0;     // negras dentro del bucle
    float wRe = 0.0f, wIm = 0.0f;
    float turn = 0.0f;         // radianes por cuarto de ventana
    float spread = 0.0f;       // giro del primer cuarto al último (radianes): la huella fina de la nota
    float seen = 0.0f;         // coherencia en la ventana, 0..1
    bool hasTurn = false;
    bool live = false;         // Adaptive en directo ya lo hacía casi igual de bien: ese golpe lo sigue decidiendo él
};

struct LearnedTable
{
    static constexpr int maxHits = 512;
    int count = 0;
    int bars = 0;
    double loopBeats = 0.0;    // negras del bucle aprendido
    float windowMs = 0.0f;     // anticipación con la que se aprendió (la huella depende de ella)
    float bpm = 0.0f;
    std::array<LearnedHit, maxHits> hits {};
};

/** Entrega una tabla nueva al hilo de audio sin bloquearlo (como TableMailbox). */
class LearnedMailbox
{
public:
    void post (const LearnedTable& table) noexcept
    {
        while (busy.test_and_set (std::memory_order_acquire)) {}
        *pending = table;
        dirty.store (true, std::memory_order_release);
        busy.clear (std::memory_order_release);
    }

    bool collect (LearnedTable& destination) noexcept
    {
        if (! dirty.load (std::memory_order_acquire) || busy.test_and_set (std::memory_order_acquire))
            return false;
        destination = *pending;
        dirty.store (false, std::memory_order_release);
        busy.clear (std::memory_order_release);
        return true;
    }

private:
    std::unique_ptr<LearnedTable> pending = std::make_unique<LearnedTable>();     // 20 KB: fuera de la pila
    std::atomic<bool> dirty { false };
    std::atomic_flag busy = ATOMIC_FLAG_INIT;
};

/** En qué está el aprendizaje. Lo escribe el hilo de audio (salvo idle/waiting, que pide la interfaz). */
enum class LearnState : int { idle = 0, waiting, recording, ready, failedStopped, failedJump, failedTooLong, failedOff };

/** Posición musical de lo que suena ahora (a la salida). */
struct MusicalTime
{
    double ppq = 0.0;
    double bpm = 120.0;
    bool valid = false;        // el transporte del DAW está en marcha y da posición
};
}
