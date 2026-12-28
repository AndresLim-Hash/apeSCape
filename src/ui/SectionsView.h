// Vista SECCIONES del visor: una columna por sección de la canción, con la cantidad de sidechain que se le quiere dar.
#pragma once

#include "Views.h"

namespace ui
{
class SectionsView : public juce::Component
{
public:
    explicit SectionsView (ApeScapeProcessor& processor) : proc (processor), columns (*this)
    {
        viewport.setViewedComponent (&columns, false);
        viewport.setScrollBarsShown (false, true);
        viewport.setScrollBarThickness (9);
        addAndMakeVisible (viewport);
    }

    void resized() override
    {
        viewport.setBounds (getLocalBounds().reduced (10, 8));
        layoutColumns();
    }

    /** Desde el temporizador de la ventana: redibuja solo si ha cambiado algo. */
    void refresh()
    {
        auto now = proc.getSections();
        const auto same = [] (const Sections::Row& a, const Sections::Row& b)
        {
            return a.id.name == b.id.name && a.id.index == b.id.index && a.amount == b.amount && a.playing == b.playing && a.waiting == b.waiting;
        };
        if (now.on == shown.on && now.state == shown.state && now.rows.size() == shown.rows.size()
            && std::equal (now.rows.begin(), now.rows.end(), shown.rows.begin(), same))
            return;
        const bool resized = now.rows.size() != shown.rows.size();
        shown = std::move (now);
        if (resized)
            layoutColumns();
        repaint();
    }

    void paint (juce::Graphics& g) override
    {
        const auto r = getLocalBounds().toFloat().reduced (0.5f);
        g.setColour (Theme::well);
        g.fillRoundedRectangle (r, 6.0f);
        g.setColour (Theme::panelEdge);
        g.drawRoundedRectangle (r, 6.0f, 1.0f);
        if (! shown.rows.empty())
            return;
        g.setColour (Theme::dim);
        g.setFont (Theme::font (14.0f));
        g.drawFittedText (shown.state == Sections::State::noDevice
                              ? Theme::u8 ("Aquí salen las secciones de tu canción en Ableton Live.\n\nPon MASTER LINK en una pista MIDI del proyecto: lo tienes en el navegador de Live, "
                                           "en Max for Live.\nSin él, todo suena con la cantidad normal.")
                              : Theme::u8 ("Este proyecto aún no tiene secciones.\n\nCrea localizadores en Arrangement o ponles nombre a las escenas en Session."),
                          getLocalBounds().reduced (60, 20), juce::Justification::centred, 6);
    }

    int numColumns() const { return (int) shown.rows.size(); }

private:
    struct Columns : juce::Component, juce::TooltipClient
    {
        explicit Columns (SectionsView& o) : owner (o) {}

        juce::String getTooltip() override
        {
            return Theme::u8 ("Cantidad de sidechain de esta sección: 100 % es lo que marcan tus etapas; 0 %, sin sidechain. Arrastra arriba o abajo (con Mayús, más fino); "
                              "doble clic vuelve al 100 %. Las secciones con el mismo nombre comparten la cantidad.");
        }

        juce::Rectangle<float> column (int i) const { return { (float) (i * owner.columnWidth), 0.0f, (float) owner.columnWidth, (float) getHeight() }; }
        static juce::Rectangle<float> bar (juce::Rectangle<float> c) { return c.reduced (6.0f, 0.0f).withTrimmedTop (24.0f).withTrimmedBottom (26.0f); }

        void paint (juce::Graphics& g) override
        {
            const auto clip = g.getClipBounds().toFloat();
            const float dimmed = owner.shown.on ? 1.0f : 0.4f;
            for (int i = 0; i < (int) owner.shown.rows.size(); ++i)
            {
                const auto c = column (i);
                if (! c.intersects (clip))
                    continue;
                const auto& row = owner.shown.rows[(size_t) i];
                const auto b = bar (c);
                const auto colour = row.playing ? Theme::good : Theme::accent;
                g.setColour (Theme::panel);
                g.fillRoundedRectangle (b, 4.0f);
                const auto fill = b.withTop (b.getBottom() - b.getHeight() * row.amount);
                g.setGradientFill (juce::ColourGradient (colour.withAlpha (0.42f * dimmed), 0.0f, b.getY(), colour.withAlpha (0.14f * dimmed), 0.0f, b.getBottom(), false));
                g.fillRoundedRectangle (fill, 4.0f);
                g.setColour (colour.withAlpha (dimmed));
                g.fillRoundedRectangle (juce::Rectangle<float> (b.getX(), juce::jmin (fill.getY(), b.getBottom() - 3.0f), b.getWidth(), 3.0f), 1.5f);
                g.setColour (row.playing || row.waiting ? (row.playing ? Theme::good : Theme::accent2) : i == hovered ? Theme::dim : Theme::panelEdge);
                g.drawRoundedRectangle (b.reduced (0.5f), 4.0f, row.playing ? 1.5f : 1.0f);

                g.setFont (Theme::font (12.5f, true));
                g.setColour ((row.playing ? Theme::good : Theme::text).withMultipliedAlpha (owner.shown.on ? 1.0f : 0.6f));
                g.drawFittedText (row.id.label(), c.withHeight (22.0f).reduced (6.0f, 0.0f).toNearestInt(), juce::Justification::centred, 1, 0.8f);
                g.setFont (Theme::font (14.0f, true));
                g.setColour (Theme::text.withMultipliedAlpha (owner.shown.on ? 1.0f : 0.6f));
                g.drawText (juce::String (juce::roundToInt (row.amount * 100.0f)) + " %", c.withTop (c.getBottom() - 24.0f), juce::Justification::centred);
                if (row.playing || row.waiting)
                {
                    g.setFont (Theme::font (11.0f));
                    g.setColour (row.playing ? Theme::good : Theme::accent2);
                    g.drawText (row.playing ? "suena" : "espera", b.withTop (b.getBottom() - 20.0f), juce::Justification::centred);
                }
            }
        }

        int at (juce::Point<int> p) const { return p.x >= 0 && p.x / owner.columnWidth < (int) owner.shown.rows.size() ? p.x / owner.columnWidth : -1; }

        void mouseMove (const juce::MouseEvent& e) override { hover (at (e.getPosition())); }
        void mouseExit (const juce::MouseEvent&) override   { hover (-1); }
        void hover (int i)
        {
            if (hovered != i)
            {
                hovered = i;
                setMouseCursor (i >= 0 ? juce::MouseCursor::UpDownResizeCursor : juce::MouseCursor::NormalCursor);
                repaint();
            }
        }

        void mouseDown (const juce::MouseEvent& e) override
        {
            // Se arrastra la sección, no la columna: la lista puede cambiar mientras tanto.
            const int i = at (e.getPosition());
            dragging = i >= 0;
            if (dragging)
            {
                id = owner.shown.rows[(size_t) i].id;
                value = initial = owner.shown.rows[(size_t) i].amount;
                lastY = e.position.y;
            }
        }

        void mouseDrag (const juce::MouseEvent& e) override
        {
            if (! dragging)
                return;
            value = juce::jlimit (0.0f, 1.0f, value - (e.position.y - lastY) / juce::jmax (1.0f, bar (column (0)).getHeight()) * (e.mods.isShiftDown() ? 0.2f : 1.0f));
            lastY = e.position.y;
            owner.proc.setSectionAmount (id, std::round (value * 100.0f) / 100.0f, false);
            owner.refresh();
        }

        void mouseUp (const juce::MouseEvent&) override
        {
            if (dragging && std::abs (value - initial) > 0.004f)
                owner.proc.sectionsEdited();
            dragging = false;
        }

        void mouseDoubleClick (const juce::MouseEvent& e) override
        {
            if (const int i = at (e.getPosition()); i >= 0)
            {
                owner.proc.setSectionAmount (owner.shown.rows[(size_t) i].id, 1.0f, true);
                dragging = false;
                owner.refresh();
            }
        }

        SectionsView& owner;
        SectionId id;
        float value = 1.0f, initial = 1.0f, lastY = 0.0f;
        int hovered = -1;
        bool dragging = false;
    };

    void layoutColumns()
    {
        const int n = juce::jmax (1, (int) shown.rows.size()), width = viewport.getWidth();
        columnWidth = juce::jlimit (84, 240, width / n);
        const bool scrolls = columnWidth * n > width;
        columns.setSize (columnWidth * n, juce::jmax (1, viewport.getHeight() - (scrolls ? 11 : 0)));
        viewport.setVisible (! shown.rows.empty());
    }

    ApeScapeProcessor& proc;
    ApeScapeProcessor::SectionsReport shown;
    int columnWidth = 120;
    juce::Viewport viewport;
    Columns columns;
};
}
