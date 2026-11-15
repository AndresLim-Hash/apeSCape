// Forma de una envolvente de ducking: puntos unidos por segmentos rectos o curvos.
// Sin dependencias del framework. La edición ocurre fuera del hilo de audio; el audio solo lee ShapeTable.
#pragma once

#include <algorithm>
#include <array>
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

    ShapeTable() { values.fill (1.0f); }

    void render (const Shape& shape) noexcept
    {
        for (int i = 0; i <= size; ++i)
            values[(size_t) i] = shape.evaluate ((float) i / (float) size);
    }

    /** Ganancia en la fase [0, 1) con interpolación lineal. */
    float at (double phase) const noexcept
    {
        const double pos = phase * (double) size;
        const int index = std::clamp ((int) pos, 0, size - 1);
        const float frac = (float) (pos - (double) index);
        return values[(size_t) index] + (values[(size_t) index + 1] - values[(size_t) index]) * frac;
    }
};

/** Curvas de fábrica propias de apeSCape. */
namespace factory
{
    inline Shape clasica()   { return Shape ({ { 0.0f, 1.0f, 0.0f }, { 0.012f, 0.0f, 0.0f }, { 0.10f, 0.0f, 0.35f }, { 0.42f, 1.0f, 0.0f }, { 1.0f, 1.0f, 0.0f } }); }
    inline Shape plana()     { return Shape(); }
}
}
