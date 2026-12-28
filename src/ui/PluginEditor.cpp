#include "PluginEditor.h"
#include "Layout.h"

using ui::paramValue;
using ui::setParam;
using ui::stageId;
using Theme::u8;
using namespace layout;

namespace
{
using R = juce::Rectangle<int>;

/** Zona útil de la pantalla donde se está abriendo la ventana: la del ratón, porque el host aún no la ha colocado. */
R screenArea()
{
    const auto& displays = juce::Desktop::getInstance().getDisplays();
    auto* display = displays.getDisplayForPoint (juce::Desktop::getMousePosition().toFloat());
    if (display == nullptr)
        display = displays.getPrimaryDisplay();
    return display != nullptr ? display->userBounds.toNearestInt() : R();
}
}

//==============================================================================
void ApeScapeEditor::Canvas::paint (juce::Graphics& g)
{
    g.fillAll (Theme::bg);
    g.setGradientFill (juce::ColourGradient (Theme::panelTop, 0.0f, 0.0f, Theme::bg, 0.0f, 54.0f, false));
    g.fillRect (0, 0, getWidth(), 54);
    g.setColour (Theme::panelEdge);
    g.fillRect (0, 54, getWidth(), 1);

    // Marca: "ape" y "ape" en blanco, "SC" (sidechain) en el color de acento.
    g.setFont (Theme::font (25.0f, true));
    juce::AttributedString name;
    name.append ("ape", Theme::font (25.0f, true), Theme::text);
    name.append ("SC", Theme::font (25.0f, true), Theme::accent);
    name.append ("ape", Theme::font (25.0f, true), Theme::text);
    name.draw (g, { 16.0f, 6.0f, 160.0f, 32.0f });
    g.setColour (Theme::dim);
    g.setFont (Theme::caps (9.0f));
    g.drawText (u8 ("BLACKPANDA  \xc2\xb7  SIDECHAIN MULTIETAPA"), 17, 35, 220, 12, juce::Justification::left);
}

//==============================================================================
ApeScapeEditor::StageButton::StageButton (ApeScapeEditor& owner, int stageIndex)
    : juce::Button ({}), editor (owner), stage (stageIndex)
{
    setTooltip (u8 ("Etapa ") + juce::String (stage + 1) + u8 (": pulsa para verla y editarla. El punto de la esquina la enciende o la apaga. "
                                                                 "Las etapas actúan en serie: cada una solo quita más.")
                + (stage < 3 ? u8 (" Con True Multiband, esta etapa actúa sobre ") + juce::String (stage == 0 ? "los graves." : stage == 1 ? "los medios." : "los agudos.")
                             : u8 (" Con True Multiband, actúa sobre la suma de las tres bandas.")));
}

void ApeScapeEditor::StageButton::paintButton (juce::Graphics& g, bool highlighted, bool)
{
    const bool selected = editor.proc.selectedStage == stage;
    const bool on = paramValue (editor.proc, stageId (stage, "on")) > 0.5f;
    const auto colour = Theme::stage (stage);
    const auto r = getLocalBounds().toFloat().reduced (0.5f);
    g.setColour (selected ? colour.withAlpha (0.22f) : Theme::well);
    g.fillRoundedRectangle (r, 5.0f);
    g.setColour (selected ? colour : (highlighted ? Theme::dim : Theme::panelEdge));
    g.drawRoundedRectangle (r, 5.0f, selected ? 1.8f : 1.0f);
    g.setColour (selected ? Theme::text : Theme::dim);
    g.setFont (Theme::font (19.0f, true));
    g.drawText (juce::String (stage + 1), r, juce::Justification::centred);
    g.setColour (on ? colour : Theme::panelEdge);
    g.fillEllipse (r.getRight() - 13.0f, r.getY() + 5.0f, 8.0f, 8.0f);
}

void ApeScapeEditor::StageButton::mouseDown (const juce::MouseEvent& e)
{
    if (e.mods.isPopupMenu() || (e.position.x > (float) getWidth() - 18.0f && e.position.y < 18.0f))
        setParam (editor.proc, stageId (stage, "on"), paramValue (editor.proc, stageId (stage, "on")) > 0.5f ? 0.0f : 1.0f);
    else
        editor.selectStage (stage);
    repaint();
}

//==============================================================================
ApeScapeEditor::ApeScapeEditor (ApeScapeProcessor& p) : juce::AudioProcessorEditor (p), proc (p)
{
    setLookAndFeel (&look);
    tooltips.setLookAndFeel (&look);
    canvas.setSize (baseWidth, baseHeight);
    addAndMakeVisible (canvas);

    buildHeader();
    buildDisplay();
    buildStagePanel();
    buildShapePanel();
    buildTriggerPanel();
    buildAlignPanel();
    buildInteractionPanel();
    buildMultibandPanel();
    buildOutputPanel();
    rebuildStageControls();
    updateVisibility();
    helpDots[secHeader] = helpButton;

    // La guía, encima de todo el lienzo: se escala con él, así que sus bocadillos siguen a los controles a cualquier tamaño.
    canvas.addChildComponent (guide);
    guide.setBounds (0, 0, baseWidth, baseHeight);

    // El estado puede cambiar entero desde otro hilo (carga de proyecto): se refresca en el de mensajes.
    juce::Component::SafePointer<ApeScapeEditor> safe (this);
    proc.onStateReplaced = [safe]
    {
        juce::MessageManager::callAsync ([safe]
        {
            if (safe != nullptr)
            {
                safe->refreshPresetList();
                safe->rebuildStageControls();
                safe->canvas.repaint();
            }
        });
    };

    // Una ventana más alta que la pantalla la recorta el host, y solo a lo alto: se abre ya con un tamaño que quepa.
    const int width = widthThatFits (proc.uiWidth > 0 ? proc.uiWidth : baseWidth, screenArea());   // antes de setConstrainer
    windowLimits.setSizeLimits (baseWidth / 2, baseHeight / 2, baseWidth * 3, baseHeight * 3);
    windowLimits.setFixedAspectRatio ((double) baseWidth / baseHeight);
    setConstrainer (&windowLimits);
    setResizable (true, true);
    setSize (width, juce::roundToInt (width * (double) baseHeight / baseWidth));

    proc.requestTruePeak (true);
    startTimerHz (30);

    // Primera apertura de una instancia nueva: el tour, cuando la ventana ya está en pantalla.
    if (! proc.tourShown && ! tourDisabledEverywhere())
        juce::Timer::callAfterDelay (400, [safe]
        {
            if (safe != nullptr && ! safe->guide.isRunning() && ! safe->proc.tourShown)
                safe->startTour (true);
        });
}

ApeScapeEditor::~ApeScapeEditor()
{
    stopTimer();
    proc.onStateReplaced = nullptr;
    proc.requestTruePeak (false);
    tooltips.setLookAndFeel (nullptr);
    setLookAndFeel (nullptr);
    setConstrainer (nullptr);      // windowLimits se destruye antes que la clase base
}

// Lo que quede fuera del lienzo (si el hueco del host no tiene su proporción) continúa el fondo y la cabecera.
void ApeScapeEditor::paint (juce::Graphics& g)
{
    g.fillAll (Theme::bg);
    const auto area = getLocalArea (&canvas, canvas.getLocalBounds().toFloat());
    const float top = area.getY(), unit = area.getWidth() / (float) baseWidth;
    g.setGradientFill (juce::ColourGradient (Theme::panelTop, 0.0f, top, Theme::bg, 0.0f, top + 54.0f * unit, false));
    g.fillRect (0.0f, 0.0f, (float) getWidth(), top + 54.0f * unit);
    g.setColour (Theme::panelEdge);
    g.fillRect (0.0f, top + 54.0f * unit, (float) getWidth(), unit);
}

void ApeScapeEditor::resized()
{
    // El lienzo, entero y centrado, tan grande como quepa. Con la proporción de siempre ocupa la ventana completa.
    const float scale = juce::jmin ((float) getWidth() / (float) baseWidth, (float) getHeight() / (float) baseHeight);
    const auto margin = [scale] (int size, int base) { return (float) juce::jmax (0, juce::roundToInt (((float) size - (float) base * scale) * 0.5f)); };
    canvas.setTopLeftPosition (0, 0);
    canvas.setTransform (juce::AffineTransform::scale (scale).translated (margin (getWidth(), baseWidth), margin (getHeight(), baseHeight)));
    proc.uiWidth = juce::roundToInt ((float) baseWidth * scale);
}

int ApeScapeEditor::widthThatFits (int wanted, juce::Rectangle<int> screen)
{
    if (screen.isEmpty())
        return wanted;
    constexpr int titleBar = 40;       // la barra de título y los bordes que añade el host
    const int widest = juce::jmin (screen.getWidth(), (screen.getHeight() - titleBar) * baseWidth / baseHeight);
    return juce::jmax (baseWidth / 2, juce::jmin (wanted, widest));
}

void ApeScapeEditor::setScale (float scale)
{
    const int width = widthThatFits (juce::roundToInt ((float) baseWidth * scale), screenArea());
    setSize (width, juce::roundToInt (width * (double) baseHeight / baseWidth));
}

//==============================================================================
Knob& ApeScapeEditor::knob (R bounds, const char* id, const char* label, const char* tooltip, juce::Colour colour)
{
    return put<Knob> (bounds, proc.parameters, id, u8 (label), u8 (tooltip), colour);
}

ChoiceBox& ApeScapeEditor::choice (R bounds, const char* id, const char* label, const char* tooltip)
{
    return put<ChoiceBox> (bounds, proc.parameters, id, u8 (label), u8 (tooltip));
}

juce::TextButton& ApeScapeEditor::button (R bounds, const char* text, const char* tooltip, std::function<void()> onClick)
{
    auto& b = put<juce::TextButton> (bounds, u8 (text));
    b.setTooltip (u8 (tooltip));
    b.onClick = std::move (onClick);
    return b;
}

//==============================================================================
void ApeScapeEditor::buildHeader()
{
    presetBox = &put<juce::ComboBox> (R (252, 14, 250, 26));
    presetBox->setComponentID ("preset");
    presetBox->setTooltip (u8 ("Presets de todo el plugin: las cuatro etapas con sus formas, el disparo, la alineación, los modos y la salida. "
                               "INIT vuelve a los valores iniciales; De fábrica trae 53 por categorías; Tus presets se guardan en este ordenador "
                               "y sirven para cualquier proyecto."));
    presetBox->setTextWhenNothingSelected (u8 ("Sin preset"));
    presetBox->onChange = [this]
    {
        const int id = presetBox->getSelectedId();
        if (id == 1)
            proc.resetToDefaults();
        else if (id >= factoryIdBase)
            proc.loadFactoryPreset (id - factoryIdBase);
        else if (id > 1)
        {
            const auto shown = presetBox->getText();
            const auto name = shown.fromFirstOccurrenceOf (u8 ("\xe2\x98\x85 "), false, false);
            const auto clean = name.isNotEmpty() ? name : shown;
            if (proc.setStateFromXml (proc.presets.load (clean)))
                proc.presetName = clean;
        }
    };
    refreshPresetList();

    button (R (508, 14, 70, 26), "Guardar", "Guarda el plugin tal como está como un preset nuevo.", [this] { savePreset(); }).setComponentID ("preset-save");
    button (R (584, 14, 30, 26), "\xe2\x8b\xaf", "Renombrar, eliminar, marcar como favorito, importar y exportar presets, y tamaño de la ventana (75 a 200 %, o ajustado a la pantalla).",
            [this] { showPresetMenu(); }).setComponentID ("preset-menu");

    for (int slot = 0; slot < 2; ++slot)
    {
        abButtons[slot] = &button (R (634 + slot * 34, 14, 30, 26), slot == 0 ? "A" : "B",
                                   "Comparación A/B: dos versiones completas del plugin. Pulsa para pasar de una a otra.", [this, slot] { proc.switchAb (slot); });
        abButtons[slot]->setClickingTogglesState (false);
    }
    button (R (704, 14, 44, 26), "A\xe2\x86\x92" "B", "Copia la versión que estás oyendo a la otra (la sobrescribe).", [this] { proc.copyAbToOther(); })
        .setComponentID ("ab-copy");
    abButtons[0]->setComponentID ("ab-a");
    abButtons[1]->setComponentID ("ab-b");

    helpButton = &button (R (756, 14, 28, 26), "?", "Ayuda: el tour de apeSCape, la guía de cada sección y el manual. Con una guía abierta, la cierra. "
                                                    "Además, deja el ratón quieto sobre cualquier control para ver qué hace.", [this] { showHelpMenu(); });
    helpButton->setComponentID ("help");
    helpButton->setColour (juce::TextButton::buttonColourId, Theme::accent.withAlpha (0.28f));
    helpButton->setColour (juce::TextButton::textColourOffId, Theme::text);

    latencyLabel = &put<juce::Label> (R (788, 14, 106, 26));
    latencyLabel->setComponentID ("latency");
    latencyLabel->setFont (Theme::font (11.5f));
    latencyLabel->setColour (juce::Label::textColourId, Theme::dim);
    latencyLabel->setJustificationType (juce::Justification::centred);
    latencyLabel->setTooltip (u8 ("Latencia que el plugin declara al DAW con los ajustes actuales; el DAW la compensa. "
                                  "Solo la añaden el disparo por Audio (su anticipación), Adaptive, el limitador del Ceiling y la Calidad x4 de los clips."));

    kickMeter = &put<ui::MeterBar> (R (900, 8, 288, 19), "KICK", Theme::dim);
    kickMeter->setComponentID ("meter-kick");
    kickMeter->setTooltip (u8 ("Pico del sidechain (el kick), de -48 a 0 dBFS; a la derecha, el máximo. Si no se mueve, el kick no llega al sidechain "
                               "y no funcionarán el modo Audio, Adaptive, Spectra, RingMod ni Auto. Pulsa para poner a cero el máximo."));
    outMeter = &put<ui::MeterBar> (R (900, 29, 288, 19), "SALIDA", Theme::good);
    outMeter->setComponentID ("meter-out");
    outMeter->setTooltip (u8 ("Pico real de la salida (true peak, medido también entre muestras), de -48 a 0 dBFS. Amarillo por encima de -6 dB, "
                              "rojo si pasa de 0 dBFS. Pulsa para poner a cero el máximo."));
}

void ApeScapeEditor::buildDisplay()
{
    const int y = displayArea.getY();
    static const char* const viewNames[3] = { "ENVOLVENTE", "SCOPE", "SECCIONES" };
    static const char* const viewTips[3] = { "Edita la forma de la etapa elegida, sobre el kick y la salida.",
                                             "Muestra la salida tras las cuatro etapas (verde) y el kick (gris), con guías a 0, -6, -12 y -24 dBFS.",
                                             "Más sidechain en el estribillo y menos en la estrofa, sin dibujar automatización: la cantidad de cada sección de la canción. "
                                             "Con Ableton Live y MASTER LINK. El porcentaje es el de la sección que suena." };
    for (int v = 0; v < 3; ++v)
    {
        viewButtons[v] = &button (R (12 + v * 104, y, v == 2 ? 124 : 100, 24), viewNames[v], viewTips[v], [this, v]
        {
            proc.sectionsView = v == 2;
            if (v < 2)
                proc.scopeView = v == 1;
            updateVisibility();
        });
        viewButtons[v]->setComponentID (v == 0 ? "view-envelope" : v == 1 ? "view-scope" : "view-sections");
    }

    envelope = &put<ui::EnvelopeEditor> (displayArea.withTrimmedTop (30), proc);
    envelope->setComponentID ("envelope");
    envelope->onEdited = [this] { canvas.repaint(); };
    playhead = &put<ui::Playhead> (juce::Rectangle<int> (0, 0, 1, 1));
    groups[plotViews].push_back (envelope);

    sectionsPanel = &put<ui::SectionsView> (displayArea.withTrimmedTop (30), proc);
    sectionsPanel->setComponentID ("sections");
    groups[sectionTools].push_back (sectionsPanel);

    // Herramientas de la envolvente (a la derecha de las pestañas).
    int x = displayArea.getRight();
    const auto tool = [&] (int width, const char* text, const char* tip, std::function<void()> action, Group group) -> juce::TextButton&
    {
        x -= width;
        auto& b = button (R (x, y, width, 24), text, tip, std::move (action));
        x -= 6;
        groups[(size_t) group].push_back (&b);
        return b;
    };
    tool (64, "Restablecer", "Deja la forma Personalizada de esta etapa en una línea plana (sin ducking). Deshacer la recupera.",
          [this] { envelope->resetShape(); }, envelopeTools).setComponentID ("env-reset");
    redoButton = &tool (62, "Rehacer", "Rehace la última edición deshecha de esta etapa.", [this] { envelope->redo(); }, envelopeTools);
    undoButton = &tool (66, "Deshacer", "Deshace la última edición de la forma de esta etapa. Cada etapa tiene su propio historial.", [this] { envelope->undo(); }, envelopeTools);
    redoButton->setComponentID ("env-redo");
    undoButton->setComponentID ("env-undo");
    auto& snap = tool (60, "Rejilla", "Con la rejilla activa, los puntos nuevos y los que se mueven caen sobre ella. Mayús la desactiva un momento.", {}, envelopeTools);
    snap.setComponentID ("env-grid");
    snap.setClickingTogglesState (true);
    snap.setToggleState (true, juce::dontSendNotification);
    snap.onClick = [this, &snap] { envelope->snap = snap.getToggleState(); };

    // Herramientas de Secciones.
    x = displayArea.getRight();
    tool (96, "Todo al 100 %", "Devuelve todas las secciones a la cantidad normal, la que marcan tus etapas.", [this] { proc.resetSectionAmounts(); }, sectionTools)
        .setComponentID ("sections-reset");
    sectionsOn = &tool (100, "Por sección", "Aplica a cada sección su cantidad. Escala la profundidad de las cuatro etapas y la Cantidad de Spectra y de RingMod; la fase, el nivel y la "
                                            "mezcla no cambian. Apagado, todo suena con la cantidad normal. Se guarda con el proyecto, no con los presets.",
                        [this] { proc.setSectionsOn (! proc.getSections().on); }, sectionTools);
    sectionsOn->setComponentID ("sections-on");
    sectionsHint = &put<juce::Label> (R (380, y, x - 386, 24));
    sectionsHint->setComponentID ("sections-hint");
    sectionsHint->setFont (Theme::font (12.0f));
    sectionsHint->setJustificationType (juce::Justification::centredRight);
    groups[sectionTools].push_back (sectionsHint);

    // Herramientas del Scope.
    x = displayArea.getRight();
    tool (26, "+", "Hace la onda más alta (zoom vertical, hasta 32x).", [this] { envelope->zoom = juce::jmin (32.0f, envelope->zoom * 2.0f); }, scopeTools)
        .setComponentID ("scope-zoom-in");
    tool (26, "\xe2\x88\x92", "Hace la onda más baja (zoom vertical, hasta 0,25x).", [this] { envelope->zoom = juce::jmax (0.25f, envelope->zoom * 0.5f); }, scopeTools)
        .setComponentID ("scope-zoom-out");
    auto& span = put<juce::ComboBox> (R (x - 70, y, 70, 24));
    span.setComponentID ("scope-span");
    x -= 76;
    span.addItemList ({ "1/8", "1/4", "1/2", "1/1", "2/1" }, 1);
    span.setSelectedId (envelope->spanIndex + 1, juce::dontSendNotification);
    span.setTooltip (u8 ("Cuánto tiempo muestra el Scope: de una corchea a dos compases. Sigue el tempo del proyecto."));
    span.onChange = [this, &span] { envelope->spanIndex = span.getSelectedId() - 1; };
    groups[scopeTools].push_back (&span);
    auto& sum = tool (52, "SUMA", "Muestra el kick y la salida sumados, como se oyen juntos: donde se cancelan, la suma se hunde. Solo cambia el dibujo.", {}, scopeTools);
    sum.setClickingTogglesState (true);
    sum.setComponentID ("scope-sum");
    sum.onClick = [this, &sum] { envelope->showSum = sum.getToggleState(); };

    addHelpDot (secDisplay, R (12, y, 336, 24), {}, Theme::accent);
}

void ApeScapeEditor::buildStagePanel()
{
    put<Panel> (stagePanel, "ETAPAS", Theme::accent);
    addHelpDot (secStages, stagePanel, "ETAPAS", Theme::accent);
    for (int s = 0; s < ape::numStages; ++s)
        put<StageButton> (R (stagePanel.getX() + 12 + s * 54, stagePanel.getY() + 32, 50, 42), *this, s)
            .setComponentID ("stage-" + juce::String (s + 1));
}

void ApeScapeEditor::rebuildStageControls()
{
    for (auto& c : stageControls)
        canvas.removeChildComponent (c.get());
    stageControls.clear();

    const int s = proc.selectedStage;
    const auto colour = Theme::stage (s);
    const int x = stagePanel.getX(), y = stagePanel.getY();
    const auto add = [this] (std::unique_ptr<juce::Component> c, R bounds)
    {
        c->setBounds (bounds);
        canvas.addAndMakeVisible (*c);
        stageControls.push_back (std::move (c));
    };

    // Mix: deslizador ancho bajo los botones de etapa.
    auto mix = std::make_unique<juce::Slider> (juce::Slider::LinearHorizontal, juce::Slider::NoTextBox);
    mix->setTooltip (u8 ("Mix: profundidad de esta etapa, de 0 a 100 %. Con 100 % la forma llega hasta el silencio donde baja del todo; "
                         "con 50 %, a la mitad del nivel (-6 dB); con 0 % la etapa no hace nada."));
    mix->setTextBoxStyle (juce::Slider::TextBoxRight, false, 58, 20);      // después del tooltip: la caja del valor lo copia
    mix->setColour (juce::Slider::trackColourId, colour);
    mix->setColour (juce::Slider::textBoxOutlineColourId, juce::Colours::transparentBlack);
    mix->setColour (juce::Slider::textBoxBackgroundColourId, juce::Colours::transparentBlack);
    mix->setColour (juce::Slider::textBoxTextColourId, Theme::text);
    struct Attached : juce::Component
    {
        std::unique_ptr<juce::Slider> slider;
        std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> attachment;
        void resized() override { slider->setBounds (getLocalBounds()); }
    };
    auto holder = std::make_unique<Attached>();
    holder->setComponentID (stageId (s, "mix"));
    holder->attachment = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (proc.parameters, stageId (s, "mix"), *mix);
    holder->addAndMakeVisible (*mix);
    holder->slider = std::move (mix);
    add (std::move (holder), R (x + 12, y + 84, 270, 28));

    add (std::make_unique<ChoiceBox> (proc.parameters, stageId (s, "rate"), u8 ("División"),
                                      u8 ("Duración del ciclo de esta etapa, en figuras del tempo del DAW (1/4 = una negra). P = con puntillo, T = tresillo. "
                                          "En MIDI y Audio es lo que dura cada ducking desde el disparo.")),
         R (x + 236, y + 30, 96, 42));
    add (std::make_unique<Knob> (proc.parameters, stageId (s, "pos"), u8 ("Posición"),
                                 u8 ("Mueve el ducking dentro del ciclo, de -1 a +1 ciclo (0: empieza en el tiempo; 0,5: a medio ciclo). "
                                     "En MIDI y Audio solo retrasa el comienzo."), colour),
         R (x + 344, y + 28, 64, 90));
    add (std::make_unique<Knob> (proc.parameters, stageId (s, "curve"), "Curva",
                                 u8 ("Deforma el tiempo de la forma sin mover sus extremos, de -100 a +100 %: hacia la derecha recupera antes, "
                                     "hacia la izquierda más tarde. A 0 % la forma queda tal cual."), colour),
         R (x + 412, y + 28, 64, 90));
    add (std::make_unique<ParamButton> (proc.parameters, stageId (s, "on"), "Activa",
                                        u8 ("Enciende o apaga esta etapa (lo mismo que el punto de su botón). Apagada no actúa, pero conserva sus ajustes."), colour),
         R (x + 484, y + 44, 54, 26));

    lastStage = s;
    if (guide.isRunning())
        guide.toFront (false);      // los controles nuevos no pueden quedar por encima de la guía abierta
    canvas.repaint();
}

void ApeScapeEditor::selectStage (int stage)
{
    proc.selectedStage = stage;
    rebuildStageControls();
}

void ApeScapeEditor::buildShapePanel()
{
    put<Panel> (shapePanel, "FORMAS", Theme::accent2);
    addHelpDot (secShapes, shapePanel, "FORMAS", Theme::accent2);
    const int x = shapePanel.getX() + 9, y = shapePanel.getY() + 30;
    const int columns = 7, width = (shapePanel.getWidth() - 18 - 5 * (columns - 1)) / columns;
    for (int i = 0; i <= ape::factory::count; ++i)
        put<ui::ShapeTile> (R (x + (i % columns) * (width + 5), y + (i / columns) * 46, width, 42), proc, i)
            .setComponentID ("shape-" + juce::String (i));

    const int top = shapePanel.getY() + 5, right = shapePanel.getRight() - 9;
    button (R (right - 86, top, 86, 22), "Mis formas", "Carga una forma guardada en la etapa elegida (como su forma Personalizada), o elimina, importa y exporta formas.",
            [this] { showShapeMenu(); }).setComponentID ("shape-library");
    button (R (right - 184, top, 92, 22), "Guardar forma", "Guarda la forma de la etapa elegida en tu biblioteca, con un nombre de hasta 48 caracteres.",
            [this] { saveShape(); }).setComponentID ("shape-save");
    button (R (right - 250, top, 60, 22), "Editar", "Copia la forma de fábrica de la etapa elegida en su Personalizada para editarla punto a punto. "
                                                   "La forma de fábrica no cambia.", [this] { envelope->makeCustom(); }).setComponentID ("shape-edit");
}

void ApeScapeEditor::buildTriggerPanel()
{
    put<Panel> (triggerPanel, "DISPARO", Theme::good);
    addHelpDot (secTrigger, triggerPanel, "DISPARO", Theme::good);
    const int x = triggerPanel.getX() + 9, y = triggerPanel.getY() + 30, w = triggerPanel.getWidth() - 18;
    choice (R (x, y, 88, 42), "trigger_mode", "Modo", "Qué dispara el ducking. Sync: el tempo del DAW, sin latencia. MIDI: cada nota que reciba el plugin, sin latencia. "
                                                    "Audio: cada golpe del kick en el sidechain; añade la anticipación como latencia.");

    groups[audioTrigger].push_back (&choice (R (x + 95, y, 88, 42), "det_algo", "Algoritmo", "Cómo reconoce los golpes. Clásico: kicks aislados y patrones normales. "
                                                                                          "Complejo: percusión por capas y ataques irregulares (usa Agrupar). Denso: redobles rápidos."));
    groups[audioTrigger].push_back (&choice (R (x + 190, y, 88, 42), "det_source", "Escucha", "De dónde toma los golpes el detector: del sidechain (lo normal: el kick enviado desde otra pista) "
                                                                                           "o de la propia entrada del plugin."));

    struct Item { const char* id; const char* label; const char* tip; };
    const Item first[] = {
        { "det_sens", "Sensib.", "Sensibilidad, de 0 a 100 %: con qué facilidad un golpe cuenta como kick. Más alto detecta golpes que destacan menos sobre lo que ya sonaba; "
                                 "demasiado alto dispara con otros sonidos." },
        { "det_thresh", "Umbral", "Nivel mínimo del golpe, de -80 a 0 dB: por debajo, nada dispara." },
        { "det_look", "Anticip.", "Anticipación, de 0 a 8 ms: el plugin mira hacia delante para bajar el bajo antes de que llegue el kick. Es la latencia del modo Audio; "
                                  "con 0 ms el ducking llega un poco tarde." },
        { "det_shift", "Desplazar", "Adelanta (-) o retrasa (+) cada ducking respecto al golpe detectado, de -4 a +4 ms." },
        { "det_dyn", "Dinámica", "Profundidad según la fuerza del golpe, de 0 a 100 %. A 0 % todos los golpes atenúan igual; más alto, un golpe flojo atenúa menos que uno fuerte." } };
    const Item second[] = {
        { "det_hpf", "Paso alto", "Filtro paso alto, de 10 Hz a 2 kHz, de lo que escucha el detector (no del sonido). Quita retumbes por debajo del kick." },
        { "det_lpf", "Paso bajo", "Filtro paso bajo, de 100 Hz a 20 kHz, de lo que escucha el detector (no del sonido). A 250 Hz los hats y las cajas no disparan." },
        { "det_minint", "Separación", "Tiempo mínimo entre dos disparos, de 2 a 250 ms. Evita dobles disparos con un kick de ataque largo." },
        { "det_group", "Agrupar", "Solo en Complejo: los ataques dentro de esta ventana (0 a 80 ms) cuentan como un solo golpe." } };
    const int kw = w / 5;
    for (int i = 0; i < 5; ++i)
        groups[audioTrigger].push_back (&knob (R (x + i * kw, y + 48, kw, 86), first[i].id, first[i].label, first[i].tip, Theme::good));
    for (int i = 0; i < 4; ++i)
        groups[audioTrigger].push_back (&knob (R (x + i * kw, y + 140, kw, 86), second[i].id, second[i].label, second[i].tip, Theme::good));

    groups[midiTrigger].push_back (&knob (R (x, y + 48, 78, 96), "midi_vel", "Velocity", "Cuánto reduce la profundidad una nota floja, de 0 a 100 %. Con 0 %, todas las notas "
                                                                                      "atenúan igual; con 100 %, la profundidad sigue a la velocity.", Theme::good));
    auto& hold = put<ParamButton> (R (x + 92, y + 82, 130, 26), proc.parameters, "midi_hold", "Mantener nota",
                                   u8 ("Mientras la nota esté pulsada, el ducking espera en su punto más bajo y sigue al soltarla. Apagado, cada nota dispara la forma entera."), Theme::good);
    groups[midiTrigger].push_back (&hold);
    auto& live = put<ParamButton> (R (x + 92, y + 50, 130, 26), proc.parameters, "midi_live", "Kick de Live",
                                   u8 ("Dispara con la pista de bombo de Ableton Live, sin enviar MIDI ni añadir latencia. Necesita MASTER LINK en una pista MIDI: "
                                       "se instala con apeSCape, búscalo en el navegador de Live."), Theme::good);
    groups[midiTrigger].push_back (&live);
    liveLabel = &put<juce::Label> (R (x, y + 152, w, 72));
    liveLabel->setComponentID ("live-hint");
    liveLabel->setFont (Theme::font (12.5f));
    liveLabel->setColour (juce::Label::textColourId, Theme::dim);
    liveLabel->setJustificationType (juce::Justification::topLeft);
    groups[midiTrigger].push_back (liveLabel);

    hintLabel = &put<juce::Label> (R (x, y + 50, w, 150));
    hintLabel->setComponentID ("sync-hint");
    hintLabel->setFont (Theme::font (12.5f));
    hintLabel->setColour (juce::Label::textColourId, Theme::dim);
    hintLabel->setJustificationType (juce::Justification::topLeft);
    hintLabel->setText (u8 ("El ducking sigue el tempo y la posición del DAW, también con el transporte parado.\n\n"
                            "Sin latencia añadida. Cada etapa repite su forma con la división que elijas."), juce::dontSendNotification);
    groups[syncTrigger].push_back (hintLabel);
}

void ApeScapeEditor::buildAlignPanel()
{
    put<Panel> (alignPanel, u8 ("ALINEACIÓN"), Theme::violet);
    addHelpDot (secAlign, alignPanel, u8 ("ALINEACIÓN"), Theme::violet);
    const int x = alignPanel.getX() + 9, y = alignPanel.getY() + 30;
    knob (R (x, y, 64, 92), "align_delay", "Delay", "Retrasa el bajo procesado para que coincida con el kick, de 0 a 20 ms, con fracciones de muestra. No añade latencia al DAW. "
                                                   "Al cambiarlo, el bajo se desliza hasta el valor nuevo (sin clics ni huecos).", Theme::violet);
    knob (R (x + 66, y, 64, 92), "align_phase", "Fase", "Gira la fase del bajo sin retrasarlo, de 0 a 360 grados, con una red de fase. En graves no es un giro exacto: la red "
                                                       "también mueve la fase según la frecuencia (a 50 Hz, unos 145° de más), así que 180 no equivale a invertir. "
                                                       "A 0 no hace nada. Auto no lo usa y lo deja a 0.", Theme::violet);
    put<ParamButton> (R (x, y + 100, 40, 26), proc.parameters, "align_invert", u8 ("Ø"),
                      u8 ("Invierte la polaridad del bajo. Pruébalo si el bajo y el kick parecen cancelarse."), Theme::violet);
    put<ParamButton> (R (x + 46, y + 100, 84, 26), proc.parameters, "align_auto", "Auto",
                      u8 ("Con el proyecto sonando y el kick en el sidechain: escucha hasta 8 golpes, mide cómo suman kick y bajo, "
                          "ajusta Delay y polaridad y lo comprueba con 4 golpes más (si no mejora, lo deshace). Si no hay una relación "
                          "fiable entre los dos, lo dice y no cambia nada. Se apaga solo."), Theme::violet);
    lamp = &put<ui::CorrelationLamp> (R (x, y + 136, 130, 40));
    lamp->setComponentID ("correlation");
    autoLabel = &put<juce::Label> (R (x, y + 182, 130, 52));
    autoLabel->setComponentID ("auto-result");
    autoLabel->setTooltip (u8 ("Resultado del último Auto: el retraso que puso, si invirtió la polaridad y la coherencia antes → después (de -1 a +1; cuanto más alta, mejor suman)."));
    autoLabel->setFont (Theme::font (11.0f));
    autoLabel->setColour (juce::Label::textColourId, Theme::dim);
    autoLabel->setJustificationType (juce::Justification::topLeft);
    autoLabel->setMinimumHorizontalScale (0.8f);
}

void ApeScapeEditor::buildInteractionPanel()
{
    put<Panel> (interactionPanel, u8 ("INTERACCIÓN"), Theme::accent2);
    addHelpDot (secInteraction, interactionPanel, u8 ("INTERACCIÓN"), Theme::accent2);
    const int x = interactionPanel.getX() + 9, y = interactionPanel.getY() + 30, w = interactionPanel.getWidth() - 18;
    choice (R (x, y, w, 26), "interaction", "", "Tres maneras más de hacer sitio al kick; solo una a la vez. Adaptive mantiene alineados kick y bajo cuando el bajo cambia de nota. "
                                               "Spectra baja el bajo solo en las frecuencias del kick. RingMod modula el bajo con el kick.");
    const auto colour = Theme::accent2;
    const int kw = w / 3;

    auto& offText = put<juce::Label> (R (x, y + 40, w, 180));
    offText.setFont (Theme::font (12.0f));
    offText.setColour (juce::Label::textColourId, Theme::dim);
    offText.setJustificationType (juce::Justification::topLeft);
    offText.setText (u8 ("Adaptive: mantiene la fase entre kick y bajo cuando el bajo cambia de nota.\n\n"
                         "Spectra: baja el bajo solo en las frecuencias que ocupa el kick.\n\n"
                         "RingMod: el kick modula el bajo, muestra a muestra.\n\nLos tres necesitan el kick en el sidechain."), juce::dontSendNotification);
    groups[interactionOff].push_back (&offText);

    groups[adaptiveGroup].push_back (&knob (R (x, y + 36, 76, 96), "adapt_look", "Anticip.", "Cuánto mira Adaptive hacia delante en cada golpe, de 20 a 200 ms: es su latencia (el DAW la compensa). Más anticipación "
                                                                                             "ve más del golpe y acierta mejor cuando la nota del bajo no es la del kick; con 100 ms va bien.", colour));
    auto& lockButton = put<ParamButton> (R (x + 82, y + 36, w - 82, 26), proc.parameters, "adapt_lock", "Phase lock",
                                         u8 ("Mientras suena el kick, el subgrave del bajo (por debajo de 100 Hz) sigue la fase del kick: quedan en fase todo "
                                             "el golpe aunque las notas sean distintas. El precio: durante el golpe ese subgrave suena a la nota del kick "
                                             "(de media 2-4 semitonos de diferencia). Con él puesto Adaptive mira al menos 80 ms por delante."), colour);
    lockButton.setComponentID ("adapt_lock");
    groups[adaptiveGroup].push_back (&lockButton);
    auto& adaptiveText = put<juce::Label> (R (x + 82, y + 66, w - 82, 70));
    adaptiveText.setFont (Theme::font (11.5f));
    adaptiveText.setColour (juce::Label::textColourId, Theme::dim);
    adaptiveText.setJustificationType (juce::Justification::topLeft);
    adaptiveText.setText (u8 ("Gira la fase del bajo en cada golpe para que sume con el kick. Phase lock: además, el subgrave sigue al kick "
                              "(en fase todo el golpe, cambiando su tono). Necesita el kick en el sidechain."),
                          juce::dontSendNotification);
    groups[adaptiveGroup].push_back (&adaptiveText);

    // Aprender: 4 u 8 compases del proyecto, analizados de antemano y guardados con él.
    learnBars = &put<juce::ComboBox> (R (x, y + 140, 64, 26));
    learnBars->addItem (u8 ("4 c."), 4);
    learnBars->addItem (u8 ("8 c."), 8);
    learnBars->setSelectedId (8, juce::dontSendNotification);
    learnBars->setTooltip (u8 ("Cuántos compases graba Aprender: los del patrón del bajo que se repite (4 u 8)."));
    groups[adaptiveGroup].push_back (learnBars);
    learnButton = &button (R (x + 70, y + 140, (w - 70) / 2 - 3, 26), "Aprender",
                           "Con el proyecto sonando: graba los compases elegidos de kick y bajo y calcula, para cada golpe, el giro de fase que mejor los suma "
                           "durante el golpe entero (no solo lo que se ve en la anticipación). Después Adaptive lo usa en cada golpe que reconoce (misma posición "
                           "y misma nota) y decide como siempre en los demás. Se guarda con el proyecto. Pulsa otra vez para cancelar.",
                           [this] { if (proc.getLearnReport().running) proc.cancelLearning(); else proc.startLearning (learnBars->getSelectedId()); });
    learnButton->setComponentID ("learn");
    groups[adaptiveGroup].push_back (learnButton);
    forgetButton = &button (R (x + 70 + (w - 70) / 2, y + 140, w - 70 - (w - 70) / 2, 26), "Olvidar",
                            "Borra lo aprendido: Adaptive vuelve a decidir cada golpe solo con su anticipación.", [this] { proc.forgetLearned(); });
    groups[adaptiveGroup].push_back (forgetButton);
    learnLabel = &put<juce::Label> (R (x, y + 172, w, 40));
    learnLabel->setComponentID ("learn-result");
    learnLabel->setFont (Theme::font (11.0f));
    learnLabel->setColour (juce::Label::textColourId, Theme::dim);
    learnLabel->setJustificationType (juce::Justification::topLeft);
    groups[adaptiveGroup].push_back (learnLabel);

    struct Item { const char* id; const char* label; const char* tip; };
    const Item spectra[] = {
        { "spec_amount", "Cantidad", "Cuánto se corta, de 0 a 100 %. A 0 % el bajo queda como está." },
        { "spec_maxcut", "Corte máx.", "Corte de la banda más fuerte del kick con la cantidad al 100 %, de 6 a 36 dB." },
        { "spec_release", "Recuper.", "Tiempo que tarda cada banda en volver cuando el kick se apaga, de 10 ms a 1 s." },
        { "spec_thresh", "Umbral", "Nivel del kick, de -80 a -20 dB, por debajo del cual no se corta nada." },
        { "spec_focus", "Foco hasta", "Frecuencia máxima del corte, de 60 Hz a 20 kHz: por encima no se corta nada. Bájala para tocar solo los graves." },
        { "spec_smooth", "Suavizado", "Reparte el corte entre bandas vecinas, de 0 a 100 %: más alto, más ancho y más natural; más bajo, más quirúrgico." } };
    for (int i = 0; i < 6; ++i)
        groups[spectraGroup].push_back (&knob (R (x + (i % 3) * kw, y + 36 + (i / 3) * 98, kw, 92), spectra[i].id, spectra[i].label, spectra[i].tip, colour));

    groups[ringGroup].push_back (&choice (R (x, y + 36, w, 42), "ring_type", "Tipo", "Amplitud: el bajo baja con cada semiciclo del kick. Anillo: multiplicación real de las dos señales, más agresiva."));
    const Item ring[] = {
        { "ring_amount", "Cantidad", "Profundidad de la modulación, de 0 a 100 %. A 0 % no hace nada." },
        { "ring_smooth", "Suave", "De 0 a 100 %. A 0 % el bajo vuelve en cada semiciclo del kick; a 100 % baja de forma continua con su envolvente." },
        { "ring_sens", "Sensib.", "Cuánto reacciona a un kick flojo, de 0 a 100 %: más alto, un kick suave modula casi como uno fuerte." } };
    for (int i = 0; i < 3; ++i)
        groups[ringGroup].push_back (&knob (R (x + i * kw, y + 88, kw, 96), ring[i].id, ring[i].label, ring[i].tip, colour));
}

void ApeScapeEditor::buildMultibandPanel()
{
    put<Panel> (multibandPanel, "TRUE MULTIBAND", Theme::accent);
    addHelpDot (secMultiband, multibandPanel, "TRUE MULTIBAND", Theme::accent);
    const int x = multibandPanel.getX() + 9, y = multibandPanel.getY() + 30, w = multibandPanel.getWidth() - 18;
    put<ParamButton> (R (x, y, 92, 26), proc.parameters, "mb_on", "Activar",
                      u8 ("Divide el bajo en tres bandas: la etapa 1 actúa sobre los graves, la 2 sobre los medios, la 3 sobre los agudos y la 4 sobre la suma. Sin latencia."));
    choice (R (x + 100, y, w - 100, 26), "mb_slope", "", "Pendiente de los cruces. Más pendiente, menos se pisan las bandas. A 6 dB/oct la suma es exactamente la entrada; "
                                                        "en las demás el nivel es plano y la fase gira.");
    crossover = &put<ui::CrossoverView> (R (x, y + 34, w, 198), proc);
    crossover->setComponentID ("crossover");
}

void ApeScapeEditor::buildOutputPanel()
{
    put<Panel> (outputPanel, "SALIDA", Theme::good);
    addHelpDot (secOutput, outputPanel, "SALIDA", Theme::good);
    const int x = outputPanel.getX() + 9, y = outputPanel.getY() + 30, w = outputPanel.getWidth() - 18, half = (w - 6) / 2;
    choice (R (x, y, half, 42), "duck_target", "Ducking sobre", "A qué parte de la señal se aplica el ducking: todo (Estéreo), solo el centro (Mid) o solo los lados (Side). "
                                                              "Solo Side deja el bajo central intacto y aparta lo ancho.");
    choice (R (x + half + 6, y, half, 42), "ceil_mode", "Ceiling", "Último paso: mantiene los picos bajo el techo. Limitador: sin distorsión, con anticipación (latencia). "
                                                                  "Clip suave: redondea los picos. Clip duro: los recorta. Apagado: no toca nada.");
    const auto colour = Theme::good;
    const int kw = w / 4;
    knob (R (x, y + 48, kw, 86), "mix", "Mezcla", "Mezcla entre la señal original (alineada en el tiempo) y la procesada, de 0 a 100 %. "
                                                  "0 %: solo la original; 100 %: solo la procesada. Por debajo de 100 % el ducking es más sutil (compresión en paralelo).", colour);
    knob (R (x + kw, y + 48, kw, 86), "out_gain", "Nivel", "Nivel de salida, de -24 a +12 dB, antes del Ceiling.", colour);
    knob (R (x + 2 * kw, y + 48, kw, 86), "width", "Anchura", "Anchura estéreo: 0 % es mono, 100 % no cambia nada, 200 % duplica los lados.", colour);
    knob (R (x + 3 * kw, y + 48, kw, 86), "mono_hz", "Mono hasta", "Frecuencia, de 20 a 300 Hz, por debajo de la cual el Mono Maker pliega los graves al centro. "
                                                                  "Solo actúa con Mono Maker encendido.", colour);

    put<ParamButton> (R (x, y + 140, half, 26), proc.parameters, "mono_on", "Mono Maker",
                      u8 ("Convierte en mono lo que hay por debajo de la frecuencia elegida. La suma a mono no cambia y lo de arriba conserva su anchura."), colour);
    choice (R (x + half + 6, y + 140, half, 26), "mono_slope", "", "Pendiente del Mono Maker: más pendiente, más completo el plegado por debajo del corte.");

    groups[ceilingOn].push_back (&knob (R (x, y + 172, kw, 62), "ceil_level", "Techo", "Nivel máximo de salida, de -12 a 0 dBFS.", colour));
    groups[limiterGroup].push_back (&knob (R (x + kw, y + 172, kw, 62), "ceil_look", "Anticip.", "Anticipación del limitador, de 0 a 5 ms: es su latencia. Con 0 ms no añade latencia pero distorsiona más.", colour));
    groups[limiterGroup].push_back (&knob (R (x + 2 * kw, y + 172, kw, 62), "ceil_release", "Recuper.", "Tiempo que tarda el limitador en devolver la ganancia, de 10 a 500 ms. "
                                                                                                         "Corto: más volumen y más bombeo; largo: más transparente.", colour));
    groups[softGroup].push_back (&knob (R (x + kw, y + 172, kw, 62), "ceil_soft", "Suavidad", "Cuánto antes del techo empieza a redondear el clip suave, de 0 a 100 %: "
                                                                                             "más alto, curva más gradual y menos armónicos bruscos.", colour));
    auto& os = put<ParamButton> (R (x + 2 * kw + 4, y + 190, w - 2 * kw - 4, 26), proc.parameters, "ceil_os", "Calidad x4",
                                 u8 ("Sobremuestreo x4 de los clips: mucho menos aliasing a cambio de 32 muestras de latencia y algo más de CPU. La salida queda 0,6 dB bajo el techo."), colour);
    groups[clipGroup].push_back (&os);
}

//==============================================================================
void ApeScapeEditor::updateVisibility()
{
    const int mode = (int) paramValue (proc, "trigger_mode"), interaction = (int) paramValue (proc, "interaction"), ceiling = (int) paramValue (proc, "ceil_mode");
    const bool shown[numGroups] = { ! proc.sectionsView && ! proc.scopeView, ! proc.sectionsView && proc.scopeView, proc.sectionsView, ! proc.sectionsView, mode == 2, mode == 1, mode == 0,
                                    interaction == 1, interaction == 2, interaction == 3, ceiling == 1, ceiling == 2, ceiling == 2 || ceiling == 3,
                                    interaction == 0, ceiling != 0 };
    for (int g = 0; g < numGroups; ++g)
        for (auto* c : groups[(size_t) g])
            c->setVisible (shown[g]);
    const int view = proc.sectionsView ? 2 : proc.scopeView ? 1 : 0;
    for (int v = 0; v < 3; ++v)
        viewButtons[v]->setToggleState (v == view, juce::dontSendNotification);
    for (int slot = 0; slot < 2; ++slot)
        abButtons[slot]->setToggleState (proc.getAbSlot() == slot, juce::dontSendNotification);
}

void ApeScapeEditor::timerCallback()
{
    const auto meters = proc.getMeters();
    kickMeter->setLevel (meters.kickPeak);
    outMeter->setLevel (std::max (meters.outputPeak, meters.outputTruePeak));
    lamp->setValue (meters.correlation);
    updateVisibility();
    if (proc.selectedStage != lastStage)
        rebuildStageControls();

    {
        using Kick = ApeScapeProcessor::LiveKick;
        const auto kick = proc.liveKickStatus();
        liveLabel->setText (kick == Kick::off ? u8 ("Dispara con cada nota que reciba el plugin.")
                            : kick == Kick::noDevice ? u8 ("Falta MASTER LINK en el proyecto. Mientras, dispara con las notas que reciba.")
                            : kick == Kick::noTrack ? u8 ("Elige en MASTER LINK la pista del bombo, en BOMBO.")
                                                    : u8 ("Sigue el bombo de la pista «") + proc.liveKickTrack() + u8 ("»."), juce::dontSendNotification);
        liveLabel->setColour (juce::Label::textColourId, kick == Kick::following ? Theme::good : kick == Kick::off ? Theme::dim : Theme::accent2);
        if (auto* hold = canvas.findChildWithID ("midi_hold"))
            hold->setEnabled (kick != Kick::noTrack && kick != Kick::following);      // con el kick de Live no hay duración que mantener
    }

    {
        using State = Sections::State;
        const auto now = proc.getSections();
        float amount = 1.0f;
        for (const auto& row : now.rows)
            if (row.playing)
                amount = row.amount;
        viewButtons[2]->setButtonText (now.on && now.state == State::ready ? "SECCIONES " + juce::String (juce::roundToInt (amount * 100.0f)) + " %" : juce::String ("SECCIONES"));
        sectionsOn->setToggleState (now.on, juce::dontSendNotification);
        sectionsHint->setText (now.state == State::noDevice ? u8 ("Falta MASTER LINK en el proyecto: suena la cantidad normal.")
                               : now.state == State::noSections ? u8 ("Sin localizadores ni escenas: suena la cantidad normal.")
                               : ! now.on ? u8 ("Apagado: todas suenan con la cantidad normal.")
                                          : juce::String(), juce::dontSendNotification);
        sectionsHint->setColour (juce::Label::textColourId, now.on && now.state == State::noDevice ? Theme::accent2 : Theme::dim);
        if (proc.sectionsView)
            sectionsPanel->refresh();
    }

    undoButton->setEnabled (envelope->canUndo());
    redoButton->setEnabled (envelope->canRedo());

    const double rate = proc.getSampleRate() > 0.0 ? proc.getSampleRate() : 48000.0;
    const int latency = proc.getLatencySamples();
    latencyLabel->setText (latency == 0 ? u8 ("Latencia: 0") : u8 ("Latencia: ") + juce::String (1000.0 * latency / rate, 1) + " ms", juce::dontSendNotification);

    // Auto: lo que está haciendo o lo que salió; la explicación completa, en el tooltip de la etiqueta.
    const auto& last = proc.getLastAutoAlign();
    const auto autoText = last.running || paramValue (proc, "align_auto") <= 0.5f ? last.summary : u8 ("Auto: esperando el kick…");
    autoLabel->setText (autoText, juce::dontSendNotification);
    const auto autoTip = last.detail.isNotEmpty() ? last.detail
                                                  : u8 ("Resultado del último Auto: el Delay y la polaridad que puso, y la coherencia en graves medida antes → después "
                                                        "(de -1 a +1; cuanto más alta, mejor suman kick y bajo).");
    if (autoLabel->getTooltip() != autoTip)
        autoLabel->setTooltip (autoTip);

    const auto learn = proc.getLearnReport();
    learnLabel->setText (learn.summary, juce::dontSendNotification);
    const auto learnTip = learn.detail.isNotEmpty() ? learn.detail
                                                    : u8 ("Lo aprendido: compases y golpes, y cuántos golpes reconoce al reproducir (los demás los decide Adaptive como siempre).");
    if (learnLabel->getTooltip() != learnTip)
        learnLabel->setTooltip (learnTip);
    learnButton->setButtonText (learn.running ? u8 ("Cancelar") : u8 ("Aprender"));
    forgetButton->setEnabled (learn.hasTable && ! learn.running);

    // Solo se redibuja lo que ha cambiado: la envolvente guarda su imagen, el cursor es una línea aparte,
    // y las miniaturas y los botones de etapa esperan a que cambie algún parámetro.
    envelope->refresh();
    const int playX = envelope->playheadX();
    playhead->setVisible (playX >= 0 && ! proc.sectionsView);
    if (playX >= 0)
    {
        const auto plot = envelope->plotBounds();
        playhead->setBounds (envelope->getX() + playX, envelope->getY() + plot.getY(), 1, plot.getHeight());
    }

    if ((++tick & 1) == 0 && crossover->isShowing())
        crossover->refresh();                   // el espectro, 15 veces por segundo

    const auto key = envelope->paramKey();
    if (key != lastParamKey)
    {
        lastParamKey = key;
        for (auto* child : canvas.getChildren())
            if (dynamic_cast<ui::ShapeTile*> (child) != nullptr || dynamic_cast<StageButton*> (child) != nullptr)
                child->repaint();
    }
}

//==============================================================================
void ApeScapeEditor::askName (const juce::String& title, const juce::String& initial, std::function<void (juce::String)> done)
{
    auto* window = new juce::AlertWindow (title, {}, juce::MessageBoxIconType::NoIcon, this);
    window->setLookAndFeel (&look);
    window->addTextEditor ("name", initial);
    if (auto* editor = window->getTextEditor ("name"))
        editor->setInputRestrictions (48);
    window->addButton ("Aceptar", 1, juce::KeyPress (juce::KeyPress::returnKey));
    window->addButton ("Cancelar", 0, juce::KeyPress (juce::KeyPress::escapeKey));
    window->enterModalState (true, juce::ModalCallbackFunction::create ([window, done = std::move (done)] (int result)
    {
        const auto name = window->getTextEditorContents ("name").trim();
        if (result == 1 && name.isNotEmpty())
            done (name);
    }), true);
}

void ApeScapeEditor::refreshPresetList()
{
    presetBox->clear (juce::dontSendNotification);
    presetBox->addItem ("INIT", 1);
    presetBox->addSeparator();
    int id = 2, selected = 0;

    // Presets de fábrica, un submenú por categoría.
    auto* root = presetBox->getRootMenu();
    root->addSectionHeader (u8 ("De fábrica"));
    const auto& factory = factoryPresets();
    for (size_t i = 0; i < factory.size();)
    {
        juce::PopupMenu sub;
        const juce::String category = u8 (factory[i].category);
        for (; i < factory.size() && category == u8 (factory[i].category); ++i)
        {
            const auto name = u8 (factory[i].name);
            sub.addItem (factoryIdBase + (int) i, name);
            if (name == proc.presetName)
                selected = factoryIdBase + (int) i;
        }
        root->addSubMenu (category, sub);
    }
    root->addSectionHeader (u8 ("Tus presets"));

    for (const auto& name : proc.presets.list())
    {
        presetBox->addItem ((proc.presets.isFavourite (name) ? u8 ("\xe2\x98\x85 ") : juce::String()) + name, id);
        if (name == proc.presetName)
            selected = id;
        ++id;
    }
    presetBox->setSelectedId (selected, juce::dontSendNotification);
}

void ApeScapeEditor::savePreset()
{
    askName ("Guardar preset", proc.presetName, [this] (juce::String name)
    {
        proc.presetName = name;
        proc.presets.save (name, proc.getStateAsXml());
        refreshPresetList();
    });
}

void ApeScapeEditor::showPresetMenu()
{
    const auto current = proc.presetName;
    const bool has = current.isNotEmpty() && proc.presets.exists (current);
    juce::PopupMenu menu, size;
    menu.addItem (1, u8 ("Renombrar…"), has);
    menu.addItem (2, "Eliminar", has);
    menu.addItem (3, "Favorito", has, has && proc.presets.isFavourite (current));
    menu.addSeparator();
    menu.addItem (4, u8 ("Importar…"));
    menu.addItem (5, u8 ("Exportar…"));
    menu.addItem (6, "Abrir la carpeta de presets");
    menu.addSeparator();
    const int percents[] = { 75, 100, 125, 150, 200 };
    for (int i = 0; i < 5; ++i)
    {
        const int width = baseWidth * percents[i] / 100;
        const bool fits = widthThatFits (width, screenArea()) == width;
        size.addItem (10 + i, juce::String (percents[i]) + (fits ? " %" : " %  (no cabe en esta pantalla)"), fits, std::abs (proc.uiWidth - width) < 3);
    }
    size.addSeparator();
    size.addItem (15, "Ajustar a la pantalla");
    menu.addSubMenu (u8 ("Tamaño de la ventana"), size);

    menu.setLookAndFeel (&look);
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (presetBox), [this, current] (int result)
    {
        const auto extension = proc.presets.getExtension();
        if (result == 1)
            askName ("Renombrar preset", current, [this, current] (juce::String name)
            {
                if (proc.presets.rename (current, name))
                    proc.presetName = name;
                refreshPresetList();
            });
        else if (result == 2)
        {
            proc.presets.remove (current);
            proc.presetName = {};
            refreshPresetList();
        }
        else if (result == 3)
        {
            proc.presets.setFavourite (current, ! proc.presets.isFavourite (current));
            refreshPresetList();
        }
        else if (result == 4)
        {
            chooser = std::make_unique<juce::FileChooser> ("Importar preset", juce::File(), "*" + extension);
            chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles, [this] (const juce::FileChooser& fc)
            {
                const auto file = fc.getResult();
                if (file.existsAsFile() && proc.setStateFromXml (file.loadFileAsString()))
                {
                    proc.presetName = file.getFileNameWithoutExtension();
                    proc.presets.save (proc.presetName, proc.getStateAsXml());
                    refreshPresetList();
                }
            });
        }
        else if (result == 5)
        {
            chooser = std::make_unique<juce::FileChooser> ("Exportar preset", juce::File::getSpecialLocation (juce::File::userDesktopDirectory)
                                                                                 .getChildFile ((current.isNotEmpty() ? current : juce::String ("apeSCape")) + extension), "*" + extension);
            chooser->launchAsync (juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::warnAboutOverwriting, [this] (const juce::FileChooser& fc)
            {
                if (fc.getResult() != juce::File())
                    fc.getResult().withFileExtension (proc.presets.getExtension()).replaceWithText (proc.getStateAsXml());
            });
        }
        else if (result == 6)
        {
            proc.presets.getFolder().createDirectory();
            proc.presets.getFolder().revealToUser();
        }
        else if (result >= 10)
        {
            const int percents[] = { 75, 100, 125, 150, 200 };
            setScale (result == 15 ? 3.0f : (float) percents[result - 10] / 100.0f);     // 15: lo máximo que quepa
        }
    });
}

void ApeScapeEditor::saveShape()
{
    askName ("Guardar forma", {}, [this] (juce::String name)
    {
        proc.shapePresets.save (name, ApeScapeProcessor::shapeToString (ui::shapeOf (proc, proc.selectedStage)));
    });
}

void ApeScapeEditor::showShapeMenu()
{
    const auto names = proc.shapePresets.list();
    juce::PopupMenu menu, remove, favourite;
    for (int i = 0; i < names.size(); ++i)
    {
        const bool fav = proc.shapePresets.isFavourite (names[i]);
        menu.addItem (100 + i, (fav ? u8 ("\xe2\x98\x85 ") : juce::String()) + names[i]);
        remove.addItem (1000 + i, names[i]);
        favourite.addItem (2000 + i, names[i], true, fav);
    }
    if (names.isEmpty())
        menu.addItem (99, u8 ("(todavía no has guardado ninguna forma)"), false);
    menu.addSeparator();
    menu.addSubMenu ("Favoritas", favourite, ! names.isEmpty());
    menu.addSubMenu ("Eliminar", remove, ! names.isEmpty());
    menu.addItem (1, u8 ("Importar…"));
    menu.addItem (2, u8 ("Exportar la forma actual…"));
    menu.addItem (3, "Abrir la carpeta de formas");

    menu.setLookAndFeel (&look);
    menu.showMenuAsync (juce::PopupMenu::Options(), [this, names] (int result)
    {
        const auto extension = proc.shapePresets.getExtension();
        const auto loadIntoStage = [this] (const juce::String& text)
        {
            // Llega como la forma Personalizada de la etapa elegida, lista para editar; la guardada no cambia.
            proc.setCustomShape (proc.selectedStage, ApeScapeProcessor::shapeFromString (text));
            setParam (proc, stageId (proc.selectedStage, "shape"), (float) ape::customShapeIndex);
        };
        if (result >= 2000)
            proc.shapePresets.setFavourite (names[result - 2000], ! proc.shapePresets.isFavourite (names[result - 2000]));
        else if (result >= 1000)
            proc.shapePresets.remove (names[result - 1000]);
        else if (result >= 100)
            loadIntoStage (proc.shapePresets.load (names[result - 100]));
        else if (result == 1)
        {
            chooser = std::make_unique<juce::FileChooser> ("Importar forma", juce::File(), "*" + extension);
            chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles, [this, loadIntoStage] (const juce::FileChooser& fc)
            {
                const auto file = fc.getResult();
                if (file.existsAsFile())
                {
                    proc.shapePresets.save (file.getFileNameWithoutExtension(), file.loadFileAsString());
                    loadIntoStage (file.loadFileAsString());
                }
            });
        }
        else if (result == 2)
        {
            chooser = std::make_unique<juce::FileChooser> ("Exportar forma", juce::File::getSpecialLocation (juce::File::userDesktopDirectory).getChildFile ("forma" + extension), "*" + extension);
            chooser->launchAsync (juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::warnAboutOverwriting, [this] (const juce::FileChooser& fc)
            {
                if (fc.getResult() != juce::File())
                    fc.getResult().withFileExtension (proc.shapePresets.getExtension())
                        .replaceWithText (ApeScapeProcessor::shapeToString (ui::shapeOf (proc, proc.selectedStage)));
            });
        }
        else if (result == 3)
        {
            proc.shapePresets.getFolder().createDirectory();
            proc.shapePresets.getFolder().revealToUser();
        }
    });
}
