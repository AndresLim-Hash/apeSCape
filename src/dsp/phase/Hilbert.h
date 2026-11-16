// Red de giro de fase: dos cadenas de pasa-todo de primer orden cuyas salidas (I y Q) están a 90 grados entre sí
// a cualquier frecuencia. Con ellas se gira la fase de una señal un ángulo cualquiera sin retrasarla:
//     salida = cos(angulo) * I + sin(angulo) * Q       (ángulo positivo = adelanto de fase)
//
// Diseño (tools/design/hilbert_design.py): 10 secciones por cadena, polos en progresión geométrica sobre el eje
// tan(pi f / fs) entre 0,7 Hz y 0,498 fs. Error máximo medido: 1,2 grados de 20 Hz a 16 kHz a 44,1, 48 y 96 kHz.
// No añade latencia. La fase común de las dos cadenas depende de la frecuencia: I no es igual a la entrada.
#pragma once

#include "../core/Biquad.h"

#include <array>

namespace ape
{
class HilbertNetwork
{
public:
    static constexpr int sectionsPerChain = 10;

    void prepare (double sampleRate) noexcept
    {
        const double lo = std::tan (pi * 0.7 / sampleRate), hi = std::tan (pi * 0.498);
        const double ratio = std::pow (hi / lo, 1.0 / (2.0 * sectionsPerChain - 1.0));
        for (int i = 0; i < 2 * sectionsPerChain; ++i)
        {
            const double t = lo * std::pow (ratio, (double) i);
            auto& section = (i % 2 == 0 ? chainI : chainQ)[(size_t) (i / 2)];
            section.c = (t - 1.0) / (t + 1.0);
            section.x1 = section.y1 = 0.0;
        }
    }

    void process (double x, double& i, double& q) noexcept
    {
        i = q = x;
        for (auto& s : chainI) i = s.process (i);
        for (auto& s : chainQ) q = s.process (q);
    }

private:
    struct AllPass   // H(z) = (c + z^-1) / (1 + c z^-1)
    {
        double c = 0.0, x1 = 0.0, y1 = 0.0;
        double process (double x) noexcept
        {
            const double y = c * (x - y1) + x1;
            x1 = x;
            y1 = y;
            return y;
        }
    };

    std::array<AllPass, sectionsPerChain> chainI, chainQ;
};
}
