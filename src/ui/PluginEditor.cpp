#include "PluginEditor.h"

using ui::paramValue;
using ui::setParam;
using ui::stageId;
using Theme::u8;

namespace
{
using R = juce::Rectangle<int>;

// Posición de los paneles sobre el lienzo de 1200 x 780.
const R displayArea { 12, 62, 1176, 290 };
const R stagePanel { 12, 360, 548, 128 };
const R shapePanel { 568, 360, 620, 128 };
const R triggerPanel { 12, 496, 296, 272 };
const R alignPanel { 316, 496, 148, 272 };
const R interactionPanel { 472, 496, 212, 272 };
const R multibandPanel { 692, 496, 236, 272 };
const R outputPanel { 936, 496, 252, 272 };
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

    const int width = proc.uiWidth > 0 ? proc.uiWidth : baseWidth;     // antes de fijar límites, que ya llaman a resized()
    setResizable (true, true);
    getConstrainer()->setFixedAspectRatio ((double) baseWidth / baseHeight);
    setResizeLimits (baseWidth / 2, baseHeight / 2, baseWidth * 3, baseHeight * 3);
    setSize (width, juce::roundToInt (width * (double) baseHeight / baseWidth));

    proc.requestTruePeak (true);
    startTimerHz (30);
}

ApeScapeEditor::~ApeScapeEditor()
{
    stopTimer();
    proc.onStateReplaced = nullptr;
    proc.requestTruePeak (false);
    tooltips.setLookAndFeel (nullptr);
    setLookAndFeel (nullptr);
}

void ApeScapeEditor::paint (juce::Graphics& g) { g.fillAll (Theme::bg); }

void ApeScapeEditor::resized()
{
    canvas.setTransform (juce::AffineTransform::scale ((float) getWidth() / (float) baseWidth));
    canvas.setTopLeftPosition (0, 0);
    proc.uiWidth = getWidth();
}

void ApeScapeEditor::setScale (float scale)
{
    setSize (juce::roundToInt (baseWidth * scale), juce::roundToInt (baseHeight * scale));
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
    presetBox->setTooltip (u8 ("Presets de todo el plugin: las cuatro etapas con sus formas, el disparo, la alineación, los modos y la salida. "
                               "Se guardan en este ordenador y sirven para cualquier proyecto."));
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

    button (R (508, 14, 70, 26), "Guardar", "Guarda el plugin tal como está como un preset nuevo.", [this] { savePreset(); });
    button (R (584, 14, 30, 26), "\xe2\x8b\xaf", "Renombrar, eliminar, marcar como favorito, importar y exportar presets, y tamaño de la ventana.", [this] { showPresetMenu(); });

    for (int slot = 0; slot < 2; ++slot)
    {
        abButtons[slot] = &button (R (634 + slot * 34, 14, 30, 26), slot == 0 ? "A" : "B",
                                   "Comparación A/B: dos versiones completas del plugin. Pulsa para pasar de una a otra.", [this, slot] { proc.switchAb (slot); });
        abButtons[slot]->setClickingTogglesState (false);
    }
    button (R (704, 14, 44, 26), "A\xe2\x86\x92" "B", "Copia la versión que estás oyendo a la otra.", [this] { proc.copyAbToOther(); });

    latencyLabel = &put<juce::Label> (R (760, 14, 130, 26));
    latencyLabel->setFont (Theme::font (11.5f));
    latencyLabel->setColour (juce::Label::textColourId, Theme::dim);
    latencyLabel->setJustificationType (juce::Justification::centred);
    latencyLabel->setTooltip (u8 ("Latencia que el plugin declara al DAW con los ajustes actuales. El DAW la compensa. "
                                  "Solo la añaden el disparo por audio, Adaptive y el Ceiling."));

    kickMeter = &put<ui::MeterBar> (R (900, 8, 288, 19), "KICK", Theme::dim);
    kickMeter->setTooltip (u8 ("Pico del sidechain (el kick). Pulsa para poner a cero el máximo."));
    outMeter = &put<ui::MeterBar> (R (900, 29, 288, 19), "SALIDA", Theme::good);
    outMeter->setTooltip (u8 ("Pico real de la salida, medido también entre muestras. En rojo si pasa de 0 dBFS. Pulsa para poner a cero el máximo."));
}

void ApeScapeEditor::buildDisplay()
{
    const int y = displayArea.getY();
    static const char* const viewNames[2] = { "ENVOLVENTE", "SCOPE" };
    static const char* const viewTips[2] = { "Edita la forma de la etapa elegida, sobre el kick y la salida.",
                                             "Muestra la salida tras las cuatro etapas (verde) y el kick (gris), con guías a 0, -6, -12 y -24 dBFS." };
    for (int v = 0; v < 2; ++v)
        viewButtons[v] = &button (R (12 + v * 104, y, 100, 24), viewNames[v], viewTips[v], [this, v] { proc.scopeView = v == 1; updateVisibility(); });

    envelope = &put<ui::EnvelopeEditor> (displayArea.withTrimmedTop (30), proc);
    envelope->onEdited = [this] { canvas.repaint(); };
    playhead = &put<ui::Playhead> (juce::Rectangle<int> (0, 0, 1, 1));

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
    tool (64, "Restablecer", "Vuelve a la línea plana. Deshacer la recupera.", [this] { envelope->resetShape(); }, envelopeTools);
    redoButton = &tool (62, "Rehacer", "Rehace la última edición deshecha de esta etapa.", [this] { envelope->redo(); }, envelopeTools);
    undoButton = &tool (66, "Deshacer", "Deshace la última edición de la forma de esta etapa.", [this] { envelope->undo(); }, envelopeTools);
    auto& snap = tool (60, "Rejilla", "Con la rejilla activa, los puntos nuevos y los que se mueven caen sobre ella. Mayús la desactiva un momento.", {}, envelopeTools);
    snap.setClickingTogglesState (true);
    snap.setToggleState (true, juce::dontSendNotification);
    snap.onClick = [this, &snap] { envelope->snap = snap.getToggleState(); };

    // Herramientas del Scope.
    x = displayArea.getRight();
    tool (26, "+", "Hace la onda más alta (zoom vertical, hasta 32x).", [this] { envelope->zoom = juce::jmin (32.0f, envelope->zoom * 2.0f); }, scopeTools);
    tool (26, "\xe2\x88\x92", "Hace la onda más baja (zoom vertical, hasta 0,25x).", [this] { envelope->zoom = juce::jmax (0.25f, envelope->zoom * 0.5f); }, scopeTools);
    auto& span = put<juce::ComboBox> (R (x - 70, y, 70, 24));
    x -= 76;
    span.addItemList ({ "1/8", "1/4", "1/2", "1/1", "2/1" }, 1);
    span.setSelectedId (envelope->spanIndex + 1, juce::dontSendNotification);
    span.setTooltip (u8 ("Cuánto tiempo muestra el Scope: de una corchea a dos compases. Sigue el tempo del proyecto."));
    span.onChange = [this, &span] { envelope->spanIndex = span.getSelectedId() - 1; };
    groups[scopeTools].push_back (&span);
    auto& sum = tool (52, "SUMA", "Muestra el kick y la salida sumados, como se oyen juntos: donde se cancelan, la suma se hunde. Solo cambia el dibujo.", {}, scopeTools);
    sum.setClickingTogglesState (true);
    sum.onClick = [this, &sum] { envelope->showSum = sum.getToggleState(); };
}

void ApeScapeEditor::buildStagePanel()
{
    put<Panel> (stagePanel, "ETAPAS", Theme::accent);
    for (int s = 0; s < ape::numStages; ++s)
        put<StageButton> (R (stagePanel.getX() + 12 + s * 54, stagePanel.getY() + 32, 50, 42), *this, s);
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
    auto mix = std::make_unique<juce::Slider> (juce::Slider::LinearHorizontal, juce::Slider::TextBoxRight);
    mix->setTextBoxStyle (juce::Slider::TextBoxRight, false, 58, 20);
    mix->setColour (juce::Slider::trackColourId, colour);
    mix->setColour (juce::Slider::textBoxOutlineColourId, juce::Colours::transparentBlack);
    mix->setColour (juce::Slider::textBoxBackgroundColourId, juce::Colours::transparentBlack);
    mix->setColour (juce::Slider::textBoxTextColourId, Theme::text);
    mix->setTooltip (u8 ("Mix: cuánto baja esta etapa el bajo, de 0 a 100 %. Con 0 % la etapa no hace nada."));
    struct Attached : juce::Component
    {
        std::unique_ptr<juce::Slider> slider;
        std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> attachment;
        void resized() override { slider->setBounds (getLocalBounds()); }
    };
    auto holder = std::make_unique<Attached>();
    holder->attachment = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (proc.parameters, stageId (s, "mix"), *mix);
    holder->addAndMakeVisible (*mix);
    holder->slider = std::move (mix);
    add (std::move (holder), R (x + 12, y + 84, 270, 28));

    add (std::make_unique<ChoiceBox> (proc.parameters, stageId (s, "rate"), u8 ("División"),
                                      u8 ("Duración del ciclo de esta etapa. P = con puntillo, T = tresillo. En MIDI y Audio es lo que dura cada ducking.")),
         R (x + 236, y + 30, 96, 42));
    add (std::make_unique<Knob> (proc.parameters, stageId (s, "pos"), u8 ("Posición"),
                                 u8 ("Mueve el ducking dentro del ciclo (en ciclos). En MIDI y Audio solo retrasa el comienzo."), colour),
         R (x + 344, y + 28, 64, 90));
    add (std::make_unique<Knob> (proc.parameters, stageId (s, "curve"), "Curva",
                                 u8 ("Deforma el tiempo de la forma sin mover sus extremos: hacia la derecha recupera antes, hacia la izquierda más tarde."), colour),
         R (x + 412, y + 28, 64, 90));
    add (std::make_unique<ParamButton> (proc.parameters, stageId (s, "on"), "Activa", u8 ("Enciende o apaga esta etapa."), colour), R (x + 484, y + 44, 54, 26));

    lastStage = s;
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
    const int x = shapePanel.getX() + 9, y = shapePanel.getY() + 30;
    const int columns = 7, width = (shapePanel.getWidth() - 18 - 5 * (columns - 1)) / columns;
    for (int i = 0; i <= ape::factory::count; ++i)
        put<ui::ShapeTile> (R (x + (i % columns) * (width + 5), y + (i / columns) * 46, width, 42), proc, i);

    const int top = shapePanel.getY() + 5, right = shapePanel.getRight() - 9;
    button (R (right - 86, top, 86, 22), "Mis formas", "Carga una forma guardada en la etapa elegida (como su forma Personalizada), o elimina, importa y exporta formas.", [this] { showShapeMenu(); });
    button (R (right - 184, top, 92, 22), "Guardar forma", "Guarda la forma de la etapa elegida en tu biblioteca, con un nombre de hasta 48 caracteres.", [this] { saveShape(); });
    button (R (right - 250, top, 60, 22), "Editar", "Copia la forma de fábrica en Personalizada para poder editarla punto a punto.", [this] { envelope->makeCustom(); });
}

void ApeScapeEditor::buildTriggerPanel()
{
    put<Panel> (triggerPanel, "DISPARO", Theme::good);
    const int x = triggerPanel.getX() + 9, y = triggerPanel.getY() + 30, w = triggerPanel.getWidth() - 18;
    choice (R (x, y, 88, 42), "trigger_mode", "Modo", "Qué dispara el ducking. Sync: el tempo del DAW, sin latencia. MIDI: cada nota que reciba el plugin, sin latencia. "
                                                    "Audio: cada golpe del sidechain; añade la anticipación como latencia.");

    groups[audioTrigger].push_back (&choice (R (x + 95, y, 88, 42), "det_algo", "Algoritmo", "Clásico: kicks aislados y patrones normales. Complejo: percusión por capas y ataques irregulares. Denso: redobles rápidos."));
    groups[audioTrigger].push_back (&choice (R (x + 190, y, 88, 42), "det_source", "Escucha", "De dónde toma los golpes el detector: del sidechain o de la propia entrada."));

    struct Item { const char* id; const char* label; const char* tip; };
    const Item first[] = {
        { "det_sens", "Sensib.", "Con qué facilidad un golpe cuenta como kick. Más alto detecta golpes que destacan menos sobre lo que ya sonaba." },
        { "det_thresh", "Umbral", "Nivel mínimo: por debajo, nada dispara." },
        { "det_look", "Anticip.", "Anticipación: tiempo que el plugin mira hacia delante para bajar el bajo antes de que llegue el kick. Es la latencia del modo Audio." },
        { "det_shift", "Desplazar", "Adelanta (-) o retrasa (+) cada ducking respecto al golpe detectado." },
        { "det_dyn", "Dinámica", "Profundidad según el golpe: con valores altos, un golpe flojo atenúa menos que uno fuerte." } };
    const Item second[] = {
        { "det_hpf", "Paso alto", "Quita los graves de lo que escucha el detector (no del sonido)." },
        { "det_lpf", "Paso bajo", "Quita los agudos de lo que escucha el detector. A 250 Hz los hats no disparan." },
        { "det_minint", "Separación", "Tiempo mínimo entre dos disparos." },
        { "det_group", "Agrupar", "Solo en Complejo: los ataques dentro de esta ventana cuentan como un solo golpe." } };
    const int kw = w / 5;
    for (int i = 0; i < 5; ++i)
        groups[audioTrigger].push_back (&knob (R (x + i * kw, y + 48, kw, 86), first[i].id, first[i].label, first[i].tip, Theme::good));
    for (int i = 0; i < 4; ++i)
        groups[audioTrigger].push_back (&knob (R (x + i * kw, y + 140, kw, 86), second[i].id, second[i].label, second[i].tip, Theme::good));

    groups[midiTrigger].push_back (&knob (R (x, y + 48, 78, 96), "midi_vel", "Velocity", "Cuánto reduce la profundidad una nota floja. Con 0 %, todas las notas atenúan igual.", Theme::good));
    auto& hold = put<ParamButton> (R (x + 92, y + 82, 130, 26), proc.parameters, "midi_hold", "Mantener nota",
                                   u8 ("Mientras la nota esté pulsada, el ducking espera en su punto más bajo y sigue al soltarla."), Theme::good);
    groups[midiTrigger].push_back (&hold);

    hintLabel = &put<juce::Label> (R (x, y + 50, w, 150));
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
    const int x = alignPanel.getX() + 9, y = alignPanel.getY() + 30;
    knob (R (x, y, 64, 92), "align_delay", "Delay", "Retrasa el bajo procesado para que coincida con el kick (0 a 20 ms). No añade latencia al DAW.", Theme::violet);
    knob (R (x + 66, y, 64, 92), "align_phase", "Fase", "Gira la fase del bajo sin retrasarlo (0 a 360 grados). A 0 no hace nada.", Theme::violet);
    put<ParamButton> (R (x, y + 100, 40, 26), proc.parameters, "align_invert", u8 ("Ø"),
                      u8 ("Invierte la polaridad del bajo. Pruébalo si el bajo y el kick parecen cancelarse."), Theme::violet);
    put<ParamButton> (R (x + 46, y + 100, 84, 26), proc.parameters, "align_auto", "Auto",
                      u8 ("Con el kick y el bajo sonando, compara los dos una vez (desde el siguiente golpe) y ajusta Delay y polaridad. "
                          "Si no llega ningún kick, no cambia nada."), Theme::violet);
    lamp = &put<ui::CorrelationLamp> (R (x, y + 136, 130, 40));
    autoLabel = &put<juce::Label> (R (x, y + 182, 130, 52));
    autoLabel->setFont (Theme::font (11.0f));
    autoLabel->setColour (juce::Label::textColourId, Theme::dim);
    autoLabel->setJustificationType (juce::Justification::topLeft);
    autoLabel->setMinimumHorizontalScale (0.8f);
}

void ApeScapeEditor::buildInteractionPanel()
{
    put<Panel> (interactionPanel, u8 ("INTERACCIÓN"), Theme::accent2);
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

    groups[adaptiveGroup].push_back (&knob (R (x, y + 36, 76, 96), "adapt_look", "Anticip.", "Cuánto mira Adaptive hacia delante: es su latencia. Con 100 ms es fiable; con menos puede corregir mal "
                                                                                             "si el kick y el bajo no comparten frecuencia.", colour));
    auto& adaptiveText = put<juce::Label> (R (x + 82, y + 40, w - 82, 150));
    adaptiveText.setFont (Theme::font (11.5f));
    adaptiveText.setColour (juce::Label::textColourId, Theme::dim);
    adaptiveText.setJustificationType (juce::Justification::topLeft);
    adaptiveText.setText (u8 ("En cada golpe gira la fase del bajo para que sume con el kick, mientras la etapa 1 lo tiene abajo.\n\nNecesita el kick en el sidechain y una etapa 1 profunda."),
                          juce::dontSendNotification);
    groups[adaptiveGroup].push_back (&adaptiveText);

    struct Item { const char* id; const char* label; const char* tip; };
    const Item spectra[] = {
        { "spec_amount", "Cantidad", "Cuánto se corta. A 0 % el bajo queda como está." },
        { "spec_maxcut", "Corte máx.", "Corte de la banda más fuerte del kick con la cantidad al 100 %." },
        { "spec_release", "Recuper.", "Tiempo que tarda cada banda en volver cuando el kick se apaga." },
        { "spec_thresh", "Umbral", "Un kick por debajo de este nivel no actúa." },
        { "spec_focus", "Foco hasta", "Por encima de esta frecuencia no se corta nada." },
        { "spec_smooth", "Suavizado", "Reparte el corte entre bandas vecinas: más alto, más ancho y más natural." } };
    for (int i = 0; i < 6; ++i)
        groups[spectraGroup].push_back (&knob (R (x + (i % 3) * kw, y + 36 + (i / 3) * 98, kw, 92), spectra[i].id, spectra[i].label, spectra[i].tip, colour));

    groups[ringGroup].push_back (&choice (R (x, y + 36, w, 42), "ring_type", "Tipo", "Amplitud: el bajo baja con cada semiciclo del kick. Anillo: multiplicación real de las dos señales, más agresiva."));
    const Item ring[] = {
        { "ring_amount", "Cantidad", "Profundidad de la modulación." },
        { "ring_smooth", "Suave", "A 0 % el bajo vuelve en cada semiciclo del kick; a 100 % baja de forma continua con su envolvente." },
        { "ring_sens", "Sensib.", "Cuánto reacciona a un kick flojo." } };
    for (int i = 0; i < 3; ++i)
        groups[ringGroup].push_back (&knob (R (x + i * kw, y + 88, kw, 96), ring[i].id, ring[i].label, ring[i].tip, colour));
}

void ApeScapeEditor::buildMultibandPanel()
{
    put<Panel> (multibandPanel, "TRUE MULTIBAND", Theme::accent);
    const int x = multibandPanel.getX() + 9, y = multibandPanel.getY() + 30, w = multibandPanel.getWidth() - 18;
    put<ParamButton> (R (x, y, 92, 26), proc.parameters, "mb_on", "Activar",
                      u8 ("Divide el bajo en tres bandas: la etapa 1 actúa sobre los graves, la 2 sobre los medios, la 3 sobre los agudos y la 4 sobre la suma. Sin latencia."));
    choice (R (x + 100, y, w - 100, 26), "mb_slope", "", "Pendiente de los cruces. Más pendiente, menos se pisan las bandas. A 6 dB/oct la suma es exactamente la entrada; "
                                                        "en las demás el nivel es plano y la fase gira.");
    crossover = &put<ui::CrossoverView> (R (x, y + 34, w, 198), proc);
}

void ApeScapeEditor::buildOutputPanel()
{
    put<Panel> (outputPanel, "SALIDA", Theme::good);
    const int x = outputPanel.getX() + 9, y = outputPanel.getY() + 30, w = outputPanel.getWidth() - 18, half = (w - 6) / 2;
    choice (R (x, y, half, 42), "duck_target", "Ducking sobre", "A qué parte de la señal se aplica el ducking: todo, solo el centro (Mid) o solo los lados (Side).");
    choice (R (x + half + 6, y, half, 42), "ceil_mode", "Ceiling", "Último paso: mantiene los picos bajo el techo. Limitador: sin distorsión, con anticipación. "
                                                                  "Clip suave: redondea. Clip duro: recorta.");
    const auto colour = Theme::good;
    const int kw = w / 4;
    knob (R (x, y + 48, kw, 86), "mix", "Mezcla", "Mezcla entre la señal original (alineada en el tiempo) y la procesada.", colour);
    knob (R (x + kw, y + 48, kw, 86), "out_gain", "Nivel", "Nivel de salida, antes del Ceiling.", colour);
    knob (R (x + 2 * kw, y + 48, kw, 86), "width", "Anchura", "Anchura estéreo: 0 % es mono, 100 % no cambia nada, 200 % duplica los lados.", colour);
    knob (R (x + 3 * kw, y + 48, kw, 86), "mono_hz", "Mono hasta", "Frecuencia por debajo de la cual el Mono Maker pliega los graves al centro.", colour);

    put<ParamButton> (R (x, y + 140, half, 26), proc.parameters, "mono_on", "Mono Maker",
                      u8 ("Convierte en mono lo que hay por debajo de la frecuencia elegida. La suma a mono no cambia y lo de arriba conserva su anchura."), colour);
    choice (R (x + half + 6, y + 140, half, 26), "mono_slope", "", "Pendiente del Mono Maker: más pendiente, más completo el plegado por debajo del corte.");

    groups[ceilingOn].push_back (&knob (R (x, y + 172, kw, 62), "ceil_level", "Techo", "Nivel máximo de salida.", colour));
    groups[limiterGroup].push_back (&knob (R (x + kw, y + 172, kw, 62), "ceil_look", "Anticip.", "Anticipación del limitador: es su latencia. Con 0 ms no añade latencia pero distorsiona más.", colour));
    groups[limiterGroup].push_back (&knob (R (x + 2 * kw, y + 172, kw, 62), "ceil_release", "Recuper.", "Tiempo que tarda el limitador en devolver la ganancia.", colour));
    groups[softGroup].push_back (&knob (R (x + kw, y + 172, kw, 62), "ceil_soft", "Suavidad", "Cuánto antes del techo empieza a redondear el clip suave.", colour));
    auto& os = put<ParamButton> (R (x + 2 * kw + 4, y + 190, w - 2 * kw - 4, 26), proc.parameters, "ceil_os", "Calidad x4",
                                 u8 ("Sobremuestreo x4 de los clips: mucho menos aliasing a cambio de 32 muestras de latencia y algo más de CPU. La salida queda 0,6 dB bajo el techo."), colour);
    groups[clipGroup].push_back (&os);
}

//==============================================================================
void ApeScapeEditor::updateVisibility()
{
    const int mode = (int) paramValue (proc, "trigger_mode"), interaction = (int) paramValue (proc, "interaction"), ceiling = (int) paramValue (proc, "ceil_mode");
    const bool shown[numGroups] = { ! proc.scopeView, proc.scopeView, mode == 2, mode == 1, mode == 0,
                                    interaction == 1, interaction == 2, interaction == 3, ceiling == 1, ceiling == 2, ceiling == 2 || ceiling == 3,
                                    interaction == 0, ceiling != 0 };
    for (int g = 0; g < numGroups; ++g)
        for (auto* c : groups[(size_t) g])
            c->setVisible (shown[g]);
    for (int v = 0; v < 2; ++v)
        viewButtons[v]->setToggleState (proc.scopeView == (v == 1), juce::dontSendNotification);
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

    undoButton->setEnabled (envelope->canUndo());
    redoButton->setEnabled (envelope->canRedo());

    const double rate = proc.getSampleRate() > 0.0 ? proc.getSampleRate() : 48000.0;
    const int latency = proc.getLatencySamples();
    latencyLabel->setText (latency == 0 ? u8 ("Latencia: 0") : u8 ("Latencia: ") + juce::String (1000.0 * latency / rate, 1) + " ms", juce::dontSendNotification);

    const auto last = proc.getLastAutoAlign();
    autoLabel->setText (paramValue (proc, "align_auto") > 0.5f ? u8 ("Auto: esperando un kick…")
                        : last.valid ? u8 ("Auto: ") + juce::String (last.delayMs, 2) + " ms" + (last.invert ? u8 (", invertido") : juce::String())
                                       + u8 ("\ncoherencia ") + juce::String (last.correlationBefore, 2) + u8 (" → ") + juce::String (last.correlationAfter, 2)
                                     : juce::String(), juce::dontSendNotification);

    // Solo se redibuja lo que ha cambiado: la envolvente guarda su imagen, el cursor es una línea aparte,
    // y las miniaturas y los botones de etapa esperan a que cambie algún parámetro.
    envelope->refresh();
    const int playX = envelope->playheadX();
    playhead->setVisible (playX >= 0);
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
        size.addItem (10 + i, juce::String (percents[i]) + " %", true, std::abs (getWidth() - baseWidth * percents[i] / 100) < 3);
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
            setScale ((float) percents[result - 10] / 100.0f);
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
