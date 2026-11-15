// Forma de una envolvente de ducking: puntos unidos por segmentos rectos o curvos.
// Sin dependencias del framework. La edición ocurre fuera del hilo de audio; el audio solo lee ShapeTable.
#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <vector>

namespace ape
{
/** Un punto de la forma. x: posición en el ciclo [0, 1]. y: ganancia [0, 1] (1 = sin atenuar).
    curve: curvatura del segmento que sale de este punto, [-1, 1] (0 = recta). */
struct ShapePoint
{
    float x = 0.0f;
    float y = 1.0f;
    float curve = 0.0f;
};

/** Interpolación de un segmento: exponencial, monótona y sin sobrepaso; con curve = 0 es una recta. */
inline float curveSegment (float t, float curve) noexcept
{
    const float a = curve * 8.0f;
    if (std::abs (a) < 1.0e-3f)
        return t;
    return std::expm1 (a * t) / std::expm1 (a);
}

/** Deforma el tiempo del ciclo sin mover sus extremos: curve > 0 adelanta la forma (recupera antes),
    curve < 0 la retrasa. curve en [-1, 1]; 0 no cambia nada. Monótona, una división por muestra. */
inline double warpPhase (double phase, float curve) noexcept
{
    if (curve == 0.0f)
        return phase;
    const double k = std::exp2 ((double) curve * 3.0);
    return phase * k / (1.0 + phase * (k - 1.0));
}

class Shape
{
public:
    Shape() : points { { 0.0f, 1.0f, 0.0f }, { 1.0f, 1.0f, 0.0f } } {}
    explicit Shape (std::vector<ShapePoint> p) : points (std::move (p)) { normalise(); }

    const std::vector<ShapePoint>& getPoints() const noexcept { return points; }

    /** Ganancia en la posición x del ciclo. */
    float evaluate (float x) const noexcept
    {
        x = std::clamp (x, 0.0f, 1.0f);
        for (size_t i = 0; i + 1 < points.size(); ++i)
        {
            const auto& a = points[i];
            const auto& b = points[i + 1];
            if (x <= b.x || i + 2 == points.size())
            {
                const float span = b.x - a.x;
                if (span <= 1.0e-9f)
                    return b.y;
                return a.y + (b.y - a.y) * curveSegment ((x - a.x) / span, a.curve);
            }
        }
        return points.back().y;
    }

private:
    // El primer punto queda en x = 0 y el último en x = 1: así el ciclo siempre está definido entero.
    void normalise()
    {
        if (points.size() < 2)
            points = { { 0.0f, 1.0f, 0.0f }, { 1.0f, 1.0f, 0.0f } };
        std::stable_sort (points.begin(), points.end(), [] (const ShapePoint& l, const ShapePoint& r) { return l.x < r.x; });
        points.front().x = 0.0f;
        points.back().x = 1.0f;
        for (auto& p : points)
        {
            p.x = std::clamp (p.x, 0.0f, 1.0f);
            p.y = std::clamp (p.y, 0.0f, 1.0f);
            p.curve = std::clamp (p.curve, -1.0f, 1.0f);
        }
    }

    std::vector<ShapePoint> points;
};

/** La forma muestreada, que es lo único que lee el hilo de audio. Tamaño fijo: ninguna reserva de memoria. */
struct ShapeTable
{
    static constexpr int size = 4096;
    std::array<float, size + 1> values {};
    float holdPhase = 0.0f;   // primera posición del mínimo: donde espera una nota MIDI mantenida

    ShapeTable() { values.fill (1.0f); }

    void render (const Shape& shape) noexcept
    {
        float lowest = 2.0f;
        for (int i = 0; i <= size; ++i)
        {
            const float v = shape.evaluate ((float) i / (float) size);
            values[(size_t) i] = v;
            if (v < lowest - 1.0e-6f)
            {
                lowest = v;
                holdPhase = (float) i / (float) size;
            }
        }
    }

    /** Ganancia en la fase [0, 1] con interpolación lineal. */
    float at (double phase) const noexcept
    {
        const double pos = phase * (double) size;
        const int index = std::clamp ((int) pos, 0, size - 1);
        const float frac = (float) (pos - (double) index);
        return values[(size_t) index] + (values[(size_t) index + 1] - values[(size_t) index]) * frac;
    }
};

/** Entrega de una tabla desde la interfaz al audio sin que el audio espere nunca.
    La interfaz escribe en el buzón (puede esperar unos microsegundos); el audio la recoge al empezar un bloque
    solo si el buzón está libre, y si no, lo intenta en el bloque siguiente. */
class TableMailbox
{
public:
    /** Hilo de la interfaz. */
    void post (const Shape& shape) noexcept
    {
        while (busy.test_and_set (std::memory_order_acquire)) {}
        pending.render (shape);
        dirty.store (true, std::memory_order_release);
        busy.clear (std::memory_order_release);
    }

    /** Hilo de audio: copia la tabla nueva en `destination` si hay una y el buzón está libre. */
    bool collect (ShapeTable& destination) noexcept
    {
        if (! dirty.load (std::memory_order_acquire) || busy.test_and_set (std::memory_order_acquire))
            return false;
        destination = pending;
        dirty.store (false, std::memory_order_release);
        busy.clear (std::memory_order_release);
        return true;
    }

private:
    ShapeTable pending;
    std::atomic<bool> dirty { false };
    std::atomic_flag busy = ATOMIC_FLAG_INIT;
};

/** Curvas de fábrica propias de apeSCape. El orden es contrato con los proyectos guardados: solo se añade al final. */
namespace factory
{
    constexpr int count = 12;

    inline const char* name (int index) noexcept
    {
        static const char* const names[count] = { "Clásica", "Ceñida", "Suelta", "Larga", "Muro", "Golpe",
                                                   "Suave", "Doble", "Corte de cola", "Fundido", "Oleada", "Puerta" };
        return names[std::clamp (index, 0, count - 1)];
    }

    inline Shape shape (int index)
    {
        using P = ShapePoint;
        switch (index)
        {
            case 0:  return Shape ({ P { 0.0f, 1.0f, 0.0f }, P { 0.004f, 0.0f, 0.0f }, P { 0.10f, 0.0f, 0.35f }, P { 0.42f, 1.0f, 0.0f }, P { 1.0f, 1.0f, 0.0f } });
            case 1:  return Shape ({ P { 0.0f, 1.0f, 0.0f }, P { 0.004f, 0.0f, 0.0f }, P { 0.06f, 0.0f, 0.25f }, P { 0.28f, 1.0f, 0.0f }, P { 1.0f, 1.0f, 0.0f } });
            case 2:  return Shape ({ P { 0.0f, 1.0f, 0.0f }, P { 0.004f, 0.0f, 0.0f }, P { 0.12f, 0.0f, 0.30f }, P { 0.65f, 1.0f, 0.0f }, P { 1.0f, 1.0f, 0.0f } });
            case 3:  return Shape ({ P { 0.0f, 1.0f, 0.0f }, P { 0.004f, 0.0f, 0.0f }, P { 0.10f, 0.0f, -0.20f }, P { 0.92f, 1.0f, 0.0f }, P { 1.0f, 1.0f, 0.0f } });
            case 4:  return Shape ({ P { 0.0f, 1.0f, 0.0f }, P { 0.004f, 0.0f, 0.0f }, P { 0.25f, 0.0f, 0.0f }, P { 0.34f, 1.0f, 0.0f }, P { 1.0f, 1.0f, 0.0f } });
            case 5:  return Shape ({ P { 0.0f, 1.0f, 0.0f }, P { 0.004f, 0.0f, 0.0f }, P { 0.03f, 0.0f, 0.20f }, P { 0.13f, 1.0f, 0.0f }, P { 1.0f, 1.0f, 0.0f } });
            case 6:  return Shape ({ P { 0.0f, 1.0f, 0.45f }, P { 0.06f, 0.0f, -0.45f }, P { 0.30f, 0.5f, 0.45f }, P { 0.55f, 1.0f, 0.0f }, P { 1.0f, 1.0f, 0.0f } });
            case 7:  return Shape ({ P { 0.0f, 1.0f, 0.0f }, P { 0.004f, 0.0f, 0.0f }, P { 0.07f, 0.0f, 0.30f }, P { 0.32f, 1.0f, 0.0f }, P { 0.50f, 1.0f, 0.0f },
                                     P { 0.504f, 0.4f, 0.0f }, P { 0.56f, 0.4f, 0.30f }, P { 0.80f, 1.0f, 0.0f }, P { 1.0f, 1.0f, 0.0f } });
            case 8:  return Shape ({ P { 0.0f, 1.0f, 0.0f }, P { 0.50f, 1.0f, 0.0f }, P { 0.55f, 0.0f, 0.0f }, P { 1.0f, 0.0f, 0.0f } });
            case 9:  return Shape ({ P { 0.0f, 1.0f, 0.0f }, P { 0.15f, 1.0f, -0.25f }, P { 0.75f, 0.0f, 0.0f }, P { 1.0f, 0.0f, 0.0f } });
            case 10: return Shape ({ P { 0.0f, 0.0f, 0.0f }, P { 0.45f, 0.0f, -0.35f }, P { 0.80f, 1.0f, 0.35f }, P { 1.0f, 0.0f, 0.0f } });
            default: return Shape ({ P { 0.0f, 0.0f, 0.0f }, P { 0.48f, 0.0f, 0.0f }, P { 0.52f, 1.0f, 0.0f }, P { 0.96f, 1.0f, 0.0f }, P { 1.0f, 0.0f, 0.0f } });
        }
    }
}
}
