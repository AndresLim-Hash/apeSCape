// Posición de los paneles sobre el lienzo de 1200 x 780 (la usan la ventana y su ayuda).
#pragma once

#include <juce_graphics/juce_graphics.h>

namespace layout
{
inline const juce::Rectangle<int> displayArea { 12, 62, 1176, 290 };
inline const juce::Rectangle<int> stagePanel { 12, 360, 548, 128 };
inline const juce::Rectangle<int> shapePanel { 568, 360, 620, 128 };
inline const juce::Rectangle<int> triggerPanel { 12, 496, 296, 272 };
inline const juce::Rectangle<int> alignPanel { 316, 496, 148, 272 };
inline const juce::Rectangle<int> interactionPanel { 472, 496, 212, 272 };
inline const juce::Rectangle<int> multibandPanel { 692, 496, 236, 272 };
inline const juce::Rectangle<int> outputPanel { 936, 496, 252, 272 };
}
