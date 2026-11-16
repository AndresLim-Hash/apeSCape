// Datos del Scope: el audio escribe picos por columna y la interfaz los lee, sin bloqueos ni reservas.
// Las columnas cubren dos compases (8 negras) y se indexan por la posición musical, así la imagen queda quieta.
#pragma once

#include <array>
#include <atomic>
#include <cmath>

struct ScopeData
{
    static constexpr int columns = 1024;
    static constexpr double beats = 8.0;

    std::array<std::atomic<float>, columns> kick {}, input {}, output {}, sum {};   // sum = kick + salida, como se oyen juntos

    // Últimas muestras de la salida (mono), para el analizador de espectro.
    static constexpr int waveSize = 16384;
    std::array<std::atomic<float>, waveSize> wave {};
    std::atomic<int> waveIndex { 0 };
    std::atomic<double> playPosition { 0.0 };      // posición actual en negras, dentro de los 8 que se muestran
    std::atomic<double> bpm { 120.0 };

    static int columnFor (double ppq) noexcept
    {
        const double wrapped = ppq / beats - std::floor (ppq / beats);
        return (int) (wrapped * columns) % columns;
    }

    /** Hilo de audio: acumula el pico de `value` en la columna de `ppq`. `last` recuerda la columna anterior de esa señal. */
    static void write (std::array<std::atomic<float>, columns>& target, int& last, double ppq, float value) noexcept
    {
        const int column = columnFor (ppq);
        const float level = std::abs (value);
        if (column != last)
        {
            last = column;
            target[(size_t) column].store (level, std::memory_order_relaxed);
        }
        else if (level > target[(size_t) column].load (std::memory_order_relaxed))
            target[(size_t) column].store (level, std::memory_order_relaxed);
    }
};
