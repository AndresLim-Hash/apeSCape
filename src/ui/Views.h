// Componentes de visualización: editor de envolventes con scope, miniaturas de formas, vista multibanda con espectro,
// medidores e indicador de coherencia. Solo leen datos publicados por el audio; nunca lo esperan ni lo bloquean.
#pragma once

#include "../plugin/PluginProcessor.h"
#include "Look.h"

#include <juce_dsp/juce_dsp.h>

namespace ui
{
inline juce::String stageId (int stage, const char* name) { return "s" + juce::String (stage + 1) + "_" + name; }

inline float paramValue (ApeScapeProcessor& p, const juce::String& id) { return p.parameters.getRawParameterValue (id)->load(); }

/** Cambia un parámetro como lo haría el usuario (el DAW lo registra como un gesto). */
inline void setParam (ApeScapeProcessor& p, const juce::String& id, float realValue)
{
    if (auto* param = p.parameters.getParameter (id))
    {
        param->beginChangeGesture();
        param->setValueNotifyingHost (param->convertTo0to1 (realValue));
        param->endChangeGesture();
    }
}

/** La forma que usa ahora una etapa: de fábrica o la personalizada. */
inline ape::Shape shapeOf (ApeScapeProcessor& p, int stage)
{
    const int index = (int) paramValue (p, stageId (stage, "shape"));
    return index >= ape::customShapeIndex ? p.getCustomShape (stage) : ape::factory::shape (index);
}

inline float dbToY (float db, juce::Rectangle<float> area, float floorDb = -48.0f)
{
    return area.getBottom() - area.getHeight() * juce::jlimit (0.0f, 1.0f, (db - floorDb) / -floorDb);
}

//==============================================================================
/** Panel grande: edita la forma de la etapa elegida sobre el kick y la salida, o muestra el Scope. */
class EnvelopeEditor : public juce::Component, public juce::SettableTooltipClient
{
public:
    explicit EnvelopeEditor (ApeScapeProcessor& processor) : proc (processor)
    {
        setTooltip (Theme::u8 ("Forma de la etapa elegida. En Personalizada: clic para añadir un punto, arrastrar para moverlo, "
                               "clic derecho para borrarlo, y arrastrar el rombo de un tramo para curvarlo. Mayús desactiva el ajuste a la rejilla. "
                               "En una forma de fábrica, arrastrar a los lados mueve el ducking dentro del ciclo y doble clic la convierte en Personalizada."));
        setBufferedToImage (true);      // se guarda dibujado: solo se rehace cuando cambia lo que muestra
    }

    /** Huella de todo lo que decide el dibujo de las etapas (parámetros, etapa elegida y formas personalizadas). */
    juce::uint64 paramKey() const
    {
        juce::uint64 h = 1469598103934665603ull;
        const auto mix = [&h] (double v)
        {
            juce::uint64 bits;
            std::memcpy (&bits, &v, sizeof (bits));
            h = (h ^ bits) * 1099511628211ull;
        };
        mix (proc.selectedStage);
        mix (paramValue (proc, "trigger_mode"));
        for (int s = 0; s < ape::numStages; ++s)
        {
            for (const char* name : { "on", "mix", "rate", "pos", "shape", "curve" })
                mix (paramValue (proc, stageId (s, name)));
            for (const auto& point : proc.getCustomShape (s).getPoints())
            {
                mix (point.x);
                mix (point.y);
                mix (point.curve);
            }
        }
        return h;
    }

    /** Desde el temporizador: redibuja solo si ha cambiado algo de lo que se ve. */
    void refresh()
    {
        juce::uint64 h = paramKey();
        const auto mix = [&h] (double v)
        {
            juce::uint64 bits;
            std::memcpy (&bits, &v, sizeof (bits));
            h = (h ^ bits) * 1099511628211ull;
        };
        mix (proc.scopeView);
        mix (snap);
        mix (showSum);
        mix (spanIndex);
        mix (zoom);
        mix (getWidth());
        mix (getHeight());

        // Las ondas de fondo son las del último tramo completo: cambian al empezar un tramo nuevo y, poco después, cuando
        // termina de llegar la salida (que va retrasada la latencia del plugin).
        const double beats = proc.scopeView ? spanBeats (spanIndex) : ApeScapeProcessor::rateBeats ((int) paramValue (proc, stageId (proc.selectedStage, "rate")));
        const double now = proc.scope.playPosition.load (std::memory_order_relaxed);
        const double rate = proc.getSampleRate() > 0.0 ? proc.getSampleRate() : 48000.0;
        const double beatsPerSecond = proc.scope.bpm.load (std::memory_order_relaxed) / 60.0;
        const double settle = (proc.getLatencySamples() / rate + 0.06) * beatsPerSecond;
        mix (std::floor (now / beats));
        if (settle < beats && beats * 2.0 <= ScopeData::beats)
            mix (now - std::floor (now / beats) * beats > settle);
        else
            mix (std::floor (now / std::max (0.05, beatsPerSecond) * 6.0));     // tramo muy corto o muy largo: seis veces por segundo

        if (h != lastKey)
        {
            lastKey = h;
            repaint();
        }
    }

    /** Posición horizontal del cursor de reproducción dentro del componente, o -1 si no se muestra. */
    int playheadX() const
    {
        if (proc.scopeView || (int) paramValue (proc, "trigger_mode") != 0)
            return -1;
        const double beats = ApeScapeProcessor::rateBeats ((int) paramValue (proc, stageId (proc.selectedStage, "rate")));
        const double now = proc.scope.playPosition.load (std::memory_order_relaxed);
        const auto area = plot();
        return (int) (area.getX() + area.getWidth() * (float) (now / beats - std::floor (now / beats)));
    }

    juce::Rectangle<int> plotBounds() const { return plot().toNearestInt(); }

    bool snap = true, showSum = false;
    int spanIndex = 3;             // Scope: 1/8, 1/4, 1/2, 1/1, 2/1
    float zoom = 1.0f;             // Scope: zoom vertical
    std::function<void()> onEdited;

    static double spanBeats (int index) { static const double beats[] = { 0.5, 1.0, 2.0, 4.0, 8.0 }; return beats[juce::jlimit (0, 4, index)]; }

    bool canUndo() const { return ! undoStack[(size_t) proc.selectedStage].empty(); }
    bool canRedo() const { return ! redoStack[(size_t) proc.selectedStage].empty(); }

    void undo() { step (undoStack, redoStack); }
    void redo() { step (redoStack, undoStack); }

    void resetShape()
    {
        pushUndo();
        commit (ape::Shape());
    }

    /** Copia la forma de fábrica actual en la personalizada y pasa a editarla. */
    void makeCustom()
    {
        const int stage = proc.selectedStage;
        if (isCustom())
            return;
        pushUndo();
        proc.setCustomShape (stage, shapeOf (proc, stage));
        setParam (proc, stageId (stage, "shape"), (float) ape::customShapeIndex);
        notify();
    }

    void paint (juce::Graphics& g) override
    {
        const auto bounds = getLocalBounds().toFloat();
        g.setColour (Theme::well);
        g.fillRoundedRectangle (bounds, 6.0f);
        const auto area = plot();

        if (proc.scopeView)
            paintScope (g, area);
        else
            paintEnvelope (g, area);

        g.setColour (Theme::panelEdge);
        g.drawRoundedRectangle (bounds.reduced (0.5f), 6.0f, 1.0f);
    }

    void mouseDown (const juce::MouseEvent& e) override
    {
        dragPoint = dragCurve = -1;
        draggingPosition = false;
        if (proc.scopeView)
            return;

        const auto area = plot();
        if (! isCustom())
        {
            draggingPosition = true;
            startPosition = paramValue (proc, stageId (proc.selectedStage, "pos"));
            if (auto* param = proc.parameters.getParameter (stageId (proc.selectedStage, "pos")))
                param->beginChangeGesture();
            return;
        }

        auto points = proc.getCustomShape (proc.selectedStage).getPoints();
        const int hit = pointAt (points, area, e.position);
        if (e.mods.isPopupMenu())
        {
            if (hit > 0 && hit < (int) points.size() - 1)
            {
                pushUndo();
                points.erase (points.begin() + hit);
                commit (ape::Shape (points));
            }
            else if (const int handle = handleAt (points, area, e.position); handle >= 0)
            {
                pushUndo();
                points[(size_t) handle].curve = 0.0f;
                commit (ape::Shape (points));
            }
            return;
        }

        pushUndo();
        if (hit >= 0)
            dragPoint = hit;
        else if (const int handle = handleAt (points, area, e.position); handle >= 0)
        {
            dragCurve = handle;
            startCurve = points[(size_t) handle].curve;
        }
        else
        {
            // Punto nuevo donde se ha hecho clic.
            const auto value = toValue (area, e.position, ! e.mods.isShiftDown());
            ape::ShapePoint added { value.x, value.y, 0.0f };
            const auto where = std::upper_bound (points.begin(), points.end(), added, [] (const ape::ShapePoint& a, const ape::ShapePoint& b) { return a.x < b.x; });
            dragPoint = (int) (where - points.begin());
            points.insert (where, added);
            commit (ape::Shape (points));
        }
    }

    void mouseDrag (const juce::MouseEvent& e) override
    {
        const auto area = plot();
        if (draggingPosition)
        {
            const float moved = (float) e.getDistanceFromDragStartX() / area.getWidth();
            if (auto* param = proc.parameters.getParameter (stageId (proc.selectedStage, "pos")))
                param->setValueNotifyingHost (param->convertTo0to1 (juce::jlimit (-1.0f, 1.0f, startPosition + moved)));
            return;
        }
        if (dragPoint < 0 && dragCurve < 0)
            return;

        auto points = proc.getCustomShape (proc.selectedStage).getPoints();
        if (dragPoint >= 0 && dragPoint < (int) points.size())
        {
            const auto value = toValue (area, e.position, snap && ! e.mods.isShiftDown());
            auto& point = points[(size_t) dragPoint];
            point.y = value.y;
            const bool end = dragPoint == 0 || dragPoint == (int) points.size() - 1;     // los extremos solo suben y bajan
            if (! end)
                point.x = juce::jlimit (points[(size_t) dragPoint - 1].x + 0.001f, points[(size_t) dragPoint + 1].x - 0.001f, value.x);
        }
        else if (dragCurve >= 0 && dragCurve + 1 < (int) points.size())
        {
            const float rising = points[(size_t) dragCurve + 1].y >= points[(size_t) dragCurve].y ? 1.0f : -1.0f;
            const float moved = (float) -e.getDistanceFromDragStartY() / area.getHeight();
            points[(size_t) dragCurve].curve = juce::jlimit (-1.0f, 1.0f, startCurve - rising * moved * 2.5f);
        }
        commit (ape::Shape (points));
    }

    void mouseUp (const juce::MouseEvent&) override
    {
        if (draggingPosition)
            if (auto* param = proc.parameters.getParameter (stageId (proc.selectedStage, "pos")))
                param->endChangeGesture();
        draggingPosition = false;
        dragPoint = dragCurve = -1;
    }

    void mouseDoubleClick (const juce::MouseEvent&) override
    {
        if (! proc.scopeView && ! isCustom())
            makeCustom();
    }

private:
    using Points = std::vector<ape::ShapePoint>;

    bool isCustom() const { return (int) paramValue (proc, stageId (proc.selectedStage, "shape")) >= ape::customShapeIndex; }
    juce::Rectangle<float> plot() const { return getLocalBounds().toFloat().reduced (14.0f, 12.0f); }

    juce::Point<float> toScreen (juce::Rectangle<float> area, float x, float y) const
    {
        return { area.getX() + x * area.getWidth(), area.getBottom() - y * area.getHeight() };
    }

    juce::Point<float> toValue (juce::Rectangle<float> area, juce::Point<float> pos, bool useSnap) const
    {
        float x = juce::jlimit (0.0f, 1.0f, (pos.x - area.getX()) / area.getWidth());
        float y = juce::jlimit (0.0f, 1.0f, (area.getBottom() - pos.y) / area.getHeight());
        if (useSnap)
        {
            x = std::round (x * 16.0f) / 16.0f;
            y = std::round (y * 8.0f) / 8.0f;
        }
        return { x, y };
    }

    int pointAt (const Points& points, juce::Rectangle<float> area, juce::Point<float> pos) const
    {
        for (int i = 0; i < (int) points.size(); ++i)
            if (toScreen (area, points[(size_t) i].x, points[(size_t) i].y).getDistanceFrom (pos) < 9.0f)
                return i;
        return -1;
    }

    /** Rombo de curvatura: en el centro de cada tramo con pendiente. */
    juce::Point<float> handlePosition (const Points& points, juce::Rectangle<float> area, int segment) const
    {
        const auto& a = points[(size_t) segment];
        const auto& b = points[(size_t) segment + 1];
        return toScreen (area, 0.5f * (a.x + b.x), a.y + (b.y - a.y) * ape::curveSegment (0.5f, a.curve));
    }

    int handleAt (const Points& points, juce::Rectangle<float> area, juce::Point<float> pos) const
    {
        for (int i = 0; i + 1 < (int) points.size(); ++i)
            if (std::abs (points[(size_t) i + 1].y - points[(size_t) i].y) > 0.02f && points[(size_t) i + 1].x - points[(size_t) i].x > 0.01f
                && handlePosition (points, area, i).getDistanceFrom (pos) < 9.0f)
                return i;
        return -1;
    }

    void pushUndo()
    {
        auto& stack = undoStack[(size_t) proc.selectedStage];
        stack.push_back ({ proc.getCustomShape (proc.selectedStage), (int) paramValue (proc, stageId (proc.selectedStage, "shape")) });
        if (stack.size() > 64)
            stack.erase (stack.begin());
        redoStack[(size_t) proc.selectedStage].clear();
    }

    struct Snapshot { ape::Shape shape; int shapeIndex; };

    void step (std::array<std::vector<Snapshot>, ape::numStages>& from, std::array<std::vector<Snapshot>, ape::numStages>& to)
    {
        const int stage = proc.selectedStage;
        if (from[(size_t) stage].empty())
            return;
        to[(size_t) stage].push_back ({ proc.getCustomShape (stage), (int) paramValue (proc, stageId (stage, "shape")) });
        const auto snapshot = from[(size_t) stage].back();
        from[(size_t) stage].pop_back();
        proc.setCustomShape (stage, snapshot.shape);
        setParam (proc, stageId (stage, "shape"), (float) snapshot.shapeIndex);
        notify();
    }

    void commit (const ape::Shape& shape)
    {
        proc.setCustomShape (proc.selectedStage, shape);
        notify();
    }

    void notify()
    {
        proc.updateHostDisplay (juce::AudioProcessor::ChangeDetails().withNonParameterStateChanged (true));   // el proyecto ha cambiado
        if (onEdited)
            onEdited();
        repaint();
    }

    /** Ganancia de una etapa en la fase dada, como la aplica el motor (sin el suavizado de 1 ms). */
    float stageGain (int stage, const ape::Shape& shape, double phase) const
    {
        const bool sync = (int) paramValue (proc, "trigger_mode") == 0;
        const float mix = paramValue (proc, stageId (stage, "on")) > 0.5f ? paramValue (proc, stageId (stage, "mix")) * 0.01f : 0.0f;
        const float curve = paramValue (proc, stageId (stage, "curve")) * 0.01f;
        const double position = paramValue (proc, stageId (stage, "pos"));
        double x = sync ? phase - position : phase - std::max (0.0, position);
        if (sync)
            x -= std::floor (x);
        else if (x < 0.0)
            return 1.0f;
        return 1.0f - mix * (1.0f - shape.evaluate ((float) ape::warpPhase (x, curve)));
    }

    void paintGrid (juce::Graphics& g, juce::Rectangle<float> area, int columns, int rows) const
    {
        for (int i = 0; i <= columns; ++i)
        {
            g.setColour (Theme::panelEdge.withAlpha (i % 4 == 0 ? 0.9f : 0.4f));
            const float x = area.getX() + area.getWidth() * (float) i / (float) columns;
            g.drawVerticalLine ((int) x, area.getY(), area.getBottom());
        }
        for (int i = 0; i <= rows; ++i)
        {
            g.setColour (Theme::panelEdge.withAlpha (i % 2 == 0 ? 0.9f : 0.4f));
            g.drawHorizontalLine ((int) (area.getY() + area.getHeight() * (float) i / (float) rows), area.getX(), area.getRight());
        }
    }

    /** Dibuja una señal del scope en el tramo [startPpq, startPpq + beats) como una silueta simétrica. */
    void paintWave (juce::Graphics& g, juce::Rectangle<float> area, const std::array<std::atomic<float>, ScopeData::columns>& data,
                    double startPpq, double beats, juce::Colour colour, float gain, bool filled) const
    {
        juce::Path top;
        const int steps = (int) area.getWidth();
        const float mid = area.getCentreY(), half = area.getHeight() * 0.5f;
        std::vector<float> levels ((size_t) steps + 1);
        // Envolvente de picos: en cada columna, el máximo de ella y sus vecinas (cubre un ciclo de un bajo de 40 Hz, así no
        // se ve la onda rectificada), y entre columnas se interpola. Si un píxel cubre varias columnas, manda el pico.
        const auto envelopeAt = [&data] (int column)
        {
            float level = 0.0f;
            for (int k = -3; k <= 3; ++k)
                level = std::max (level, data[(size_t) ((column + k + ScopeData::columns) % ScopeData::columns)].load (std::memory_order_relaxed));
            return level;
        };
        const double columnsPerStep = beats / ScopeData::beats * ScopeData::columns / steps;
        for (int i = 0; i <= steps; ++i)
        {
            const double ppq = startPpq + beats * i / steps;
            const double exact = (ppq / ScopeData::beats - std::floor (ppq / ScopeData::beats)) * ScopeData::columns;
            const int column = (int) exact % ScopeData::columns;
            const float frac = (float) (exact - std::floor (exact));
            float level = envelopeAt (column) * (1.0f - frac) + envelopeAt ((column + 1) % ScopeData::columns) * frac;
            for (int extra = 1; extra < (int) columnsPerStep; ++extra)
                level = std::max (level, envelopeAt ((column + extra) % ScopeData::columns));
            levels[(size_t) i] = juce::jmin (1.0f, level * gain);
        }
        top.startNewSubPath (area.getX(), mid - levels[0] * half);
        for (int i = 1; i <= steps; ++i)
            top.lineTo (area.getX() + (float) i, mid - levels[(size_t) i] * half);
        for (int i = steps; i >= 0; --i)
            top.lineTo (area.getX() + (float) i, mid + levels[(size_t) i] * half);
        top.closeSubPath();
        g.setColour (colour.withMultipliedAlpha (filled ? 0.45f : 0.16f));
        g.fillPath (top);
        g.setColour (colour.withMultipliedAlpha (filled ? 0.9f : 0.5f));
        g.strokePath (top, juce::PathStrokeType (1.0f));
    }

    void paintEnvelope (juce::Graphics& g, juce::Rectangle<float> area)
    {
        const int stage = proc.selectedStage;
        const double beats = ApeScapeProcessor::rateBeats ((int) paramValue (proc, stageId (stage, "rate")));
        paintGrid (g, area, 16, 8);

        // Kick y salida del último ciclo completo, de fondo.
        const double now = proc.scope.playPosition.load (std::memory_order_relaxed);
        const double cycleStart = std::floor (now / beats) * beats - beats;
        paintWave (g, area, proc.scope.kick, cycleStart, beats, Theme::dim, 1.0f, false);
        paintWave (g, area, proc.scope.output, cycleStart, beats, Theme::stage (stage), 1.0f, false);

        // Las otras etapas activas, tenues; la elegida, encima.
        for (int pass = 0; pass < 2; ++pass)
            for (int s = 0; s < ape::numStages; ++s)
            {
                const bool selected = s == stage;
                if (selected != (pass == 1) || (! selected && paramValue (proc, stageId (s, "on")) < 0.5f))
                    continue;
                const auto shape = shapeOf (proc, s);
                const double ratio = beats / ApeScapeProcessor::rateBeats ((int) paramValue (proc, stageId (s, "rate")));
                // Al editar una forma personalizada se dibuja la forma tal cual (los puntos caen sobre ella); el efecto real,
                // con Mix, Posición y Curva, se ve como una línea fina aparte.
                const bool raw = selected && isCustom();
                juce::Path path, effective;
                const int steps = (int) area.getWidth();
                for (int i = 0; i <= steps; ++i)
                {
                    const float x = (float) i / (float) steps;
                    const double phase = (double) x * (selected ? 1.0 : ratio);
                    const auto real = toScreen (area, x, stageGain (s, shape, selected ? phase : phase - std::floor (phase)));
                    const auto p = raw ? toScreen (area, x, shape.evaluate (x)) : real;
                    i == 0 ? path.startNewSubPath (p) : path.lineTo (p);
                    i == 0 ? effective.startNewSubPath (real) : effective.lineTo (real);
                }
                const auto colour = Theme::stage (s);
                if (raw)
                {
                    g.setColour (Theme::text.withAlpha (0.45f));
                    const float dashes[] = { 4.0f, 4.0f };
                    juce::Path dashed;
                    juce::PathStrokeType (1.2f).createDashedStroke (dashed, effective, dashes, 2);
                    g.fillPath (dashed);
                }
                if (selected)
                {
                    juce::Path fill (path);
                    fill.lineTo (area.getBottomRight());
                    fill.lineTo (area.getBottomLeft());
                    fill.closeSubPath();
                    g.setGradientFill (juce::ColourGradient (colour.withAlpha (0.22f), 0.0f, area.getY(), colour.withAlpha (0.0f), 0.0f, area.getBottom(), false));
                    g.fillPath (fill);
                    g.setColour (colour.withAlpha (0.25f));
                    g.strokePath (path, juce::PathStrokeType (5.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
                }
                g.setColour (colour.withAlpha (selected ? 1.0f : 0.35f));
                g.strokePath (path, juce::PathStrokeType (selected ? 2.2f : 1.2f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
            }

        // Puntos y rombos de la forma personalizada.
        if (isCustom())
        {
            const auto points = proc.getCustomShape (stage).getPoints();
            for (int i = 0; i + 1 < (int) points.size(); ++i)
                if (std::abs (points[(size_t) i + 1].y - points[(size_t) i].y) > 0.02f && points[(size_t) i + 1].x - points[(size_t) i].x > 0.01f)
                {
                    const auto h = handlePosition (points, area, i);
                    juce::Path diamond;
                    diamond.addQuadrilateral (h.x, h.y - 5.0f, h.x + 5.0f, h.y, h.x, h.y + 5.0f, h.x - 5.0f, h.y);
                    g.setColour (Theme::well);
                    g.fillPath (diamond);
                    g.setColour (Theme::stage (stage));
                    g.strokePath (diamond, juce::PathStrokeType (1.3f));
                }
            for (const auto& point : points)
            {
                const auto p = toScreen (area, point.x, point.y);
                g.setColour (Theme::well);
                g.fillEllipse (juce::Rectangle<float> (11.0f, 11.0f).withCentre (p));
                g.setColour (Theme::text);
                g.drawEllipse (juce::Rectangle<float> (11.0f, 11.0f).withCentre (p), 1.8f);
            }
        }

        // El cursor de reproducción lo dibuja un componente aparte (Playhead), para no rehacer todo esto en cada fotograma.

        g.setColour (Theme::dim);
        g.setFont (Theme::font (11.0f));
        g.drawText ("100 %", area.withHeight (14.0f).translated (4.0f, 2.0f), juce::Justification::topLeft);
        g.drawText ("0 %", area.withTop (area.getBottom() - 16.0f).translated (4.0f, 0.0f), juce::Justification::bottomLeft);
    }

    void paintScope (juce::Graphics& g, juce::Rectangle<float> area)
    {
        const double beats = spanBeats (spanIndex);
        const double now = proc.scope.playPosition.load (std::memory_order_relaxed);
        const double start = std::floor (now / beats) * beats - beats;        // el último tramo completo: imagen estable

        // Guías de nivel a 0, -6, -12 y -24 dBFS (con el zoom aplicado), arriba y abajo.
        g.setFont (Theme::font (10.5f));
        for (const float db : { 0.0f, -6.0f, -12.0f, -24.0f })
        {
            const float level = std::pow (10.0f, db / 20.0f) * zoom;
            if (level > 1.0f)
                continue;
            for (const float sign : { -1.0f, 1.0f })
            {
                const float y = area.getCentreY() + sign * level * area.getHeight() * 0.5f;
                g.setColour (Theme::panelEdge.withAlpha (db == 0.0f ? 1.0f : 0.6f));
                g.drawHorizontalLine ((int) y, area.getX(), area.getRight());
            }
            g.setColour (Theme::dim);
            g.drawText (juce::String ((int) db) + " dB", juce::Rectangle<float> (area.getX() + 3.0f, area.getCentreY() - level * area.getHeight() * 0.5f - 13.0f, 50.0f, 12.0f),
                        juce::Justification::left);
        }
        for (int i = 0; i <= 8; ++i)
        {
            g.setColour (Theme::panelEdge.withAlpha (i % 2 == 0 ? 0.8f : 0.35f));
            g.drawVerticalLine ((int) (area.getX() + area.getWidth() * (float) i / 8.0f), area.getY(), area.getBottom());
        }

        if (showSum)
            paintWave (g, area, proc.scope.sum, start, beats, Theme::warning, zoom, true);
        else
        {
            paintWave (g, area, proc.scope.kick, start, beats, Theme::dim, zoom, true);
            paintWave (g, area, proc.scope.output, start, beats, Theme::good, zoom, true);
        }
    }

    ApeScapeProcessor& proc;
    std::array<std::vector<Snapshot>, ape::numStages> undoStack, redoStack;
    int dragPoint = -1, dragCurve = -1;
    bool draggingPosition = false;
    float startPosition = 0.0f, startCurve = 0.0f;
    juce::uint64 lastKey = 0;
};

/** Cursor de reproducción sobre la envolvente: una línea que se mueve sola, sin redibujar lo que tiene debajo. */
class Playhead : public juce::Component
{
public:
    Playhead() { setInterceptsMouseClicks (false, false); }

    void paint (juce::Graphics& g) override
    {
        g.setColour (Theme::text.withAlpha (0.35f));
        g.fillRect (getLocalBounds().withWidth (1));
    }
};

//==============================================================================
/** Miniatura de una forma: al pulsarla se asigna a la etapa elegida. */
class ShapeTile : public juce::Button
{
public:
    ShapeTile (ApeScapeProcessor& processor, int shapeIndex)
        : juce::Button ({}), proc (processor), index (shapeIndex)
    {
        setTooltip (description (index) + Theme::u8 (" Pulsa para asignarla a la etapa elegida."));
    }

    /** Qué hace cada forma, para su tooltip (alto = el bajo suena entero; abajo = silencio). */
    static juce::String description (int index)
    {
        static const char* const texts[ape::factory::count] = {
            "Clásica: cae de golpe con el kick y vuelve con una curva hacia el 40 % del ciclo. El bombeo de siempre.",
            "Ceñida: como la Clásica, pero vuelve antes (hacia el 30 % del ciclo). Hueco corto que deja respirar al bajo.",
            "Suelta: vuelve tarde, hacia dos tercios del ciclo. Bombeo largo y muy marcado.",
            "Larga: vuelve despacio durante casi todo el ciclo; el bajo apenas llega arriba antes del golpe siguiente.",
            "Muro: silencio completo durante el primer cuarto del ciclo y vuelta rápida. Un hueco exacto para el kick.",
            "Golpe: hueco muy breve (hasta el 13 % del ciclo). Solo aparta el ataque del kick y deja la cola del bajo.",
            "Suave: baja y sube sin aristas, sin un corte instantáneo. Para bajos sostenidos, sin clics.",
            "Doble: dos huecos por ciclo, el segundo a medio ciclo y menos profundo (baja al 40 %).",
            "Corte de cola: deja pasar la primera mitad del ciclo y silencia la segunda, hasta el golpe siguiente.",
            "Fundido: mantiene el bajo y lo funde hasta el silencio hacia el final del ciclo.",
            "Oleada: silencio en la primera mitad, el bajo crece hasta el 80 % del ciclo y vuelve a caer. Para efectos y transiciones.",
            "Puerta: el bajo solo suena en la segunda mitad del ciclo, como una puerta rítmica (gate) de un paso." };
        return index >= ape::customShapeIndex ? Theme::u8 ("Personalizada: tu propia forma, punto a punto en el editor de arriba. Cada etapa guarda la suya.")
                                              : Theme::u8 (texts[juce::jlimit (0, ape::factory::count - 1, index)]);
    }

    void paintButton (juce::Graphics& g, bool highlighted, bool) override
    {
        const int stage = proc.selectedStage;
        const bool selected = (int) paramValue (proc, stageId (stage, "shape")) == index;
        const auto r = getLocalBounds().toFloat().reduced (0.5f);
        const auto colour = Theme::stage (stage);
        g.setColour (selected ? colour.withAlpha (0.14f) : Theme::well);
        g.fillRoundedRectangle (r, 5.0f);
        g.setColour (selected ? colour : (highlighted ? Theme::dim : Theme::panelEdge));
        g.drawRoundedRectangle (r, 5.0f, selected ? 1.6f : 1.0f);

        const auto shape = index >= ape::customShapeIndex ? proc.getCustomShape (stage) : ape::factory::shape (index);
        const auto area = r.reduced (7.0f, 6.0f).withTrimmedBottom (13.0f);
        juce::Path path;
        for (int i = 0; i <= 60; ++i)
        {
            const float x = (float) i / 60.0f;
            const juce::Point<float> p (area.getX() + x * area.getWidth(), area.getBottom() - shape.evaluate (x) * area.getHeight());
            i == 0 ? path.startNewSubPath (p) : path.lineTo (p);
        }
        g.setColour (selected ? colour : Theme::dim);
        g.strokePath (path, juce::PathStrokeType (1.5f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

        g.setColour (selected ? Theme::text : Theme::dim);
        g.setFont (Theme::font (10.5f));
        g.drawText (index >= ape::customShapeIndex ? juce::String ("Personalizada") : Theme::u8 (ape::factory::name (index)),
                    r.withTop (r.getBottom() - 16.0f).reduced (3.0f, 0.0f), juce::Justification::centred, false);
    }

    void clicked() override { setParam (proc, stageId (proc.selectedStage, "shape"), (float) index); }

private:
    ApeScapeProcessor& proc;
    int index;
};

//==============================================================================
/** True Multiband: los dos cruces sobre el espectro de la salida. Arrastrar una línea mueve el cruce;
    pulsar el nombre de una banda la deja sola (y otra vez para volver a oír todas). */
class CrossoverView : public juce::Component, public juce::SettableTooltipClient
{
public:
    explicit CrossoverView (ApeScapeProcessor& processor) : proc (processor)
    {
        setTooltip (Theme::u8 ("Cruces del True Multiband sobre el espectro de la salida. Arrastra una línea para mover un cruce "
                               "(doble clic la devuelve a su valor). Pulsa el nombre de una banda para escucharla sola."));
        spectrum.fill (-100.0f);
        for (int i = 0; i < fftSize; ++i)
            window[(size_t) i] = 0.5f - 0.5f * std::cos (juce::MathConstants<float>::twoPi * (float) i / (float) (fftSize - 1));
    }

    /** Recalcula el espectro (desde el temporizador de la interfaz). */
    void refresh()
    {
        const int end = proc.scope.waveIndex.load (std::memory_order_relaxed);
        for (int i = 0; i < fftSize; ++i)
            buffer[(size_t) i] = proc.scope.wave[(size_t) ((end - fftSize + i + ScopeData::waveSize * 2) % ScopeData::waveSize)].load (std::memory_order_relaxed) * window[(size_t) i];
        std::fill (buffer.begin() + fftSize, buffer.end(), 0.0f);
        fft.performFrequencyOnlyForwardTransform (buffer.data());
        for (int i = 0; i < fftSize / 2; ++i)
        {
            const float db = juce::Decibels::gainToDecibels (buffer[(size_t) i] * 4.0f / (float) fftSize, -100.0f);
            spectrum[(size_t) i] = std::max (db, spectrum[(size_t) i] - 3.0f);      // caída suave (se refresca 15 veces por segundo)
        }
        repaint();
    }

    void paint (juce::Graphics& g) override
    {
        const auto area = getLocalBounds().toFloat();
        g.setColour (Theme::well);
        g.fillRoundedRectangle (area, 5.0f);
        const bool on = paramValue (proc, "mb_on") > 0.5f;
        const float low = paramValue (proc, "mb_low"), high = std::max (paramValue (proc, "mb_high"), low * 1.26f);
        const int solo = (int) paramValue (proc, "mb_solo");
        const float x1 = xFor (low), x2 = xFor (high);
        const juce::Rectangle<float> bands[3] = { area.withRight (x1), area.withLeft (x1).withRight (x2), area.withLeft (x2) };
        static const char* const names[3] = { "GRAVES", "MEDIOS", "AGUDOS" };

        for (int b = 0; b < 3; ++b)
        {
            const bool muted = solo != 0 && solo != b + 1;
            g.setColour (Theme::stage (b).withAlpha (on ? (muted ? 0.04f : 0.13f) : 0.03f));
            g.fillRect (bands[b]);
        }

        // Espectro de la salida.
        const double rate = proc.getSampleRate() > 0.0 ? proc.getSampleRate() : 48000.0;
        juce::Path path;
        path.startNewSubPath (area.getX(), area.getBottom());
        float lastX = -10.0f, peak = -100.0f;
        for (int i = 1; i < fftSize / 2; ++i)
        {
            const float f = (float) (i * rate / fftSize);
            if (f < 20.0f || f > 20000.0f)
                continue;
            // En agudos caen muchos puntos por píxel: se dibuja uno, con el pico de todos.
            peak = std::max (peak, spectrum[(size_t) i]);
            if (xFor (f) - lastX < 1.0f)
                continue;
            lastX = xFor (f);
            path.lineTo (lastX, juce::jmap (juce::jlimit (-84.0f, 0.0f, peak), -84.0f, 0.0f, area.getBottom(), area.getY() + 4.0f));
            peak = -100.0f;
        }
        path.lineTo (area.getRight(), area.getBottom());
        path.closeSubPath();
        g.setColour (Theme::text.withAlpha (0.10f));
        g.fillPath (path);
        g.setColour (Theme::text.withAlpha (0.35f));
        g.strokePath (path, juce::PathStrokeType (1.0f));

        g.setFont (Theme::font (9.5f));
        for (const int f : { 50, 100, 200, 500, 1000, 2000, 5000, 10000 })
        {
            g.setColour (Theme::panelEdge.withAlpha (0.6f));
            g.drawVerticalLine ((int) xFor ((float) f), area.getY(), area.getBottom());
            g.setColour (Theme::dim.withAlpha (0.8f));
            g.drawText (f >= 1000 ? juce::String (f / 1000) + "k" : juce::String (f), juce::Rectangle<float> (xFor ((float) f) + 2.0f, area.getBottom() - 12.0f, 30.0f, 11.0f), juce::Justification::left);
        }

        for (int b = 0; b < 3; ++b)
        {
            const bool soloed = solo == b + 1;
            g.setColour (on ? (soloed ? Theme::text : Theme::stage (b)) : Theme::dim.withAlpha (0.5f));
            g.setFont (Theme::caps (9.5f));
            g.drawText (juce::String (names[b]) + (soloed ? " (sola)" : ""), bands[b].withHeight (14.0f).translated (0.0f, 3.0f), juce::Justification::centred, false);
        }
        for (int line = 0; line < 2; ++line)
        {
            const float x = line == 0 ? x1 : x2, hz = line == 0 ? low : high;
            g.setColour (on ? Theme::text : Theme::dim.withAlpha (0.5f));
            g.fillRect (x - 0.75f, area.getY(), 1.5f, area.getHeight());
            g.setFont (Theme::font (10.5f, true));
            const auto label = hz >= 1000.0f ? juce::String (hz / 1000.0f, 2) + " kHz" : juce::String (juce::roundToInt (hz)) + " Hz";
            g.drawText (label, juce::Rectangle<float> (x + 3.0f, area.getY() + 18.0f + 13.0f * (float) line, 60.0f, 12.0f), juce::Justification::left);
        }
        g.setColour (Theme::panelEdge);
        g.drawRoundedRectangle (area.reduced (0.5f), 5.0f, 1.0f);
    }

    void mouseDown (const juce::MouseEvent& e) override
    {
        const float x1 = xFor (paramValue (proc, "mb_low")), x2 = xFor (paramValue (proc, "mb_high"));
        dragging = std::abs (e.position.x - x1) < 7.0f ? 0 : std::abs (e.position.x - x2) < 7.0f ? 1 : -1;
        if (dragging >= 0)
        {
            if (auto* param = proc.parameters.getParameter (dragging == 0 ? "mb_low" : "mb_high"))
                param->beginChangeGesture();
        }
        else if (e.position.y < 20.0f)
        {
            const int band = e.position.x < x1 ? 1 : e.position.x < x2 ? 2 : 3;
            setParam (proc, "mb_solo", (int) paramValue (proc, "mb_solo") == band ? 0.0f : (float) band);
        }
    }

    void mouseDrag (const juce::MouseEvent& e) override
    {
        if (dragging < 0)
            return;
        const float hz = 20.0f * std::pow (1000.0f, juce::jlimit (0.0f, 1.0f, e.position.x / (float) getWidth()));
        // Una línea empuja a la otra: nunca quedan a menos de un tercio de octava.
        if (dragging == 0 && hz * 1.26f > paramValue (proc, "mb_high"))
            setParam (proc, "mb_high", hz * 1.26f);
        if (dragging == 1 && hz / 1.26f < paramValue (proc, "mb_low"))
            setParam (proc, "mb_low", hz / 1.26f);
        if (auto* param = proc.parameters.getParameter (dragging == 0 ? "mb_low" : "mb_high"))
            param->setValueNotifyingHost (param->convertTo0to1 (hz));
    }

    void mouseUp (const juce::MouseEvent&) override
    {
        if (dragging >= 0)
            if (auto* param = proc.parameters.getParameter (dragging == 0 ? "mb_low" : "mb_high"))
                param->endChangeGesture();
        dragging = -1;
    }

    void mouseDoubleClick (const juce::MouseEvent& e) override
    {
        for (const auto* id : { "mb_low", "mb_high" })
            if (std::abs (e.position.x - xFor (paramValue (proc, id))) < 7.0f)
                if (auto* param = proc.parameters.getParameter (id))
                    setParam (proc, id, param->convertFrom0to1 (param->getDefaultValue()));
    }

private:
    float xFor (float hz) const { return (float) getWidth() * std::log (juce::jlimit (20.0f, 20000.0f, hz) / 20.0f) / std::log (1000.0f); }

    static constexpr int fftOrder = 13, fftSize = 1 << fftOrder;      // 8192 puntos: 6 Hz por punto a 48 kHz, suficiente para ver los graves
    ApeScapeProcessor& proc;
    juce::dsp::FFT fft { fftOrder };
    std::array<float, fftSize> window {};
    std::array<float, fftSize * 2> buffer {};
    std::array<float, fftSize / 2> spectrum {};
    int dragging = -1;
};

//==============================================================================
/** Medidor de pico horizontal con su lectura en dB. Clic para poner a cero el máximo. */
class MeterBar : public juce::Component, public juce::SettableTooltipClient
{
public:
    MeterBar (juce::String name, juce::Colour colour) : title (std::move (name)), tint (colour) {}

    void setLevel (float linear)
    {
        const float newHeld = std::max (held, linear);
        // Solo se redibuja si cambia lo que se ve: la barra (en pasos de 0,25 dB) o la lectura del máximo.
        const int step = juce::roundToInt (juce::Decibels::gainToDecibels (linear, -60.0f) * 4.0f);
        const bool changed = step != lastStep || newHeld != held;
        level = linear;
        held = newHeld;
        lastStep = step;
        if (changed)
            repaint();
    }

    void mouseDown (const juce::MouseEvent&) override { held = 0.0f; repaint(); }

    void paint (juce::Graphics& g) override
    {
        auto r = getLocalBounds().toFloat();
        g.setColour (Theme::dim);
        g.setFont (Theme::caps (9.5f));
        g.drawText (title, r.removeFromLeft (38.0f), juce::Justification::centredLeft);
        const auto text = r.removeFromRight (54.0f);
        const auto bar = r.reduced (2.0f, 5.0f);
        g.setColour (Theme::well);
        g.fillRoundedRectangle (bar, 3.0f);
        const float db = juce::Decibels::gainToDecibels (level, -60.0f);
        const float fraction = juce::jlimit (0.0f, 1.0f, (db + 48.0f) / 48.0f);
        g.setColour (level > 1.0f ? Theme::danger : (db > -6.0f ? Theme::warning : tint));
        g.fillRoundedRectangle (bar.withWidth (bar.getWidth() * fraction), 3.0f);
        const float heldDb = juce::Decibels::gainToDecibels (held, -60.0f);
        g.setColour (held > 1.0f ? Theme::danger : Theme::text);
        g.setFont (Theme::font (11.0f, true));
        g.drawText (heldDb <= -59.0f ? juce::String ("-inf") : juce::String (heldDb, 1) + " dB", text, juce::Justification::centredRight);
    }

private:
    juce::String title;
    juce::Colour tint;
    float level = 0.0f, held = 0.0f;
    int lastStep = -1000;
};

/** Indicador de coherencia entre kick y bajo: verde si se suman, rojo si se cancelan, apagado si no hay nada que medir. */
class CorrelationLamp : public juce::Component, public juce::SettableTooltipClient
{
public:
    CorrelationLamp()
    {
        setTooltip (Theme::u8 ("Coherencia entre el kick y el bajo por debajo de 200 Hz, medida solo mientras suena el kick. +1: se suman. "
                               "-1: se cancelan. Cerca de 0: no hay relación estable. Necesita el kick en el sidechain."));
    }

    void setValue (float newValue)
    {
        if (std::abs (newValue - value) < 0.005f)
            return;
        value = newValue;
        repaint();
    }

    void paint (juce::Graphics& g) override
    {
        auto r = getLocalBounds().toFloat();
        const auto lamp = r.removeFromLeft (r.getHeight()).reduced (4.0f);
        const bool idle = std::abs (value) < 0.02f;
        const auto colour = idle ? Theme::panelEdge
                                 : value > 0.5f ? Theme::good : value > 0.0f ? Theme::warning : value > -0.5f ? Theme::accent2 : Theme::danger;
        g.setColour (colour.withAlpha (0.25f));
        g.fillEllipse (lamp.expanded (3.0f));
        g.setColour (colour);
        g.fillEllipse (lamp);

        // Barra de -1 a +1 con el centro marcado.
        const auto bar = r.reduced (6.0f, r.getHeight() * 0.5f - 3.0f);
        g.setColour (Theme::well);
        g.fillRoundedRectangle (bar, 3.0f);
        const float centre = bar.getCentreX(), end = centre + value * bar.getWidth() * 0.5f;
        g.setColour (colour);
        g.fillRoundedRectangle (juce::Rectangle<float> (std::min (centre, end), bar.getY(), std::abs (end - centre), bar.getHeight()), 3.0f);
        g.setColour (Theme::dim);
        g.fillRect (centre - 0.5f, bar.getY() - 2.0f, 1.0f, bar.getHeight() + 4.0f);
        g.setColour (Theme::text);
        g.setFont (Theme::font (11.0f, true));
        g.drawText (idle ? juce::String ("--") : juce::String (value > 0 ? "+" : "") + juce::String (value, 2), getLocalBounds().toFloat().withTop ((float) getHeight() - 13.0f),
                    juce::Justification::centredRight);
    }

private:
    float value = 0.0f;
};
}
