// Ventana de apeSCape. Todo se dibuja sobre un lienzo de tamaño fijo (1200 x 780) que se escala entero:
// así nada se deforma al redimensionar ni con el escalado de pantalla de Windows o macOS.
#pragma once

#include "Views.h"

class ApeScapeEditor final : public juce::AudioProcessorEditor,
                             private juce::Timer
{
public:
    explicit ApeScapeEditor (ApeScapeProcessor&);
    ~ApeScapeEditor() override;

    void paint (juce::Graphics&) override;
    void resized() override;

    static constexpr int baseWidth = 1200, baseHeight = 780;
    static constexpr int factoryIdBase = 10000;    // identificadores de los presets de fábrica en la lista

private:
    /** Lienzo de tamaño fijo: pinta el fondo, la cabecera y los marcos. */
    struct Canvas : juce::Component
    {
        void paint (juce::Graphics&) override;
    };

    /** Botón de etapa: pulsar la elige; pulsar su punto la enciende o la apaga. */
    class StageButton : public juce::Button
    {
    public:
        StageButton (ApeScapeEditor& owner, int stageIndex);
        void paintButton (juce::Graphics&, bool, bool) override;
        void mouseDown (const juce::MouseEvent&) override;

    private:
        ApeScapeEditor& editor;
        int stage;
    };

    template <typename T, typename... Args>
    T& put (juce::Rectangle<int> bounds, Args&&... args)
    {
        auto component = std::make_unique<T> (std::forward<Args> (args)...);
        component->setBounds (bounds);
        canvas.addAndMakeVisible (*component);
        auto& ref = *component;
        owned.push_back (std::move (component));
        return ref;
    }

    Knob& knob (juce::Rectangle<int> bounds, const char* id, const char* label, const char* tooltip, juce::Colour colour = Theme::accent);
    ChoiceBox& choice (juce::Rectangle<int> bounds, const char* id, const char* label, const char* tooltip);
    juce::TextButton& button (juce::Rectangle<int> bounds, const char* text, const char* tooltip, std::function<void()> onClick);

    void buildHeader();
    void buildDisplay();
    void buildStagePanel();
    void buildShapePanel();
    void buildTriggerPanel();
    void buildAlignPanel();
    void buildInteractionPanel();
    void buildMultibandPanel();
    void buildOutputPanel();
    void rebuildStageControls();
    void selectStage (int stage);
    void updateVisibility();
    void timerCallback() override;

    void refreshPresetList();
    void savePreset();
    void showPresetMenu();
    void showShapeMenu();
    void saveShape();
    void askName (const juce::String& title, const juce::String& initial, std::function<void (juce::String)> done);
    void setScale (float scale);

    ApeScapeProcessor& proc;
    ApeLook look;
    Canvas canvas;
    juce::TooltipWindow tooltips { this, 600 };
    std::vector<std::unique_ptr<juce::Component>> owned, stageControls;
    std::unique_ptr<juce::FileChooser> chooser;

    ui::EnvelopeEditor* envelope = nullptr;
    ui::CrossoverView* crossover = nullptr;
    ui::MeterBar* kickMeter = nullptr;
    ui::MeterBar* outMeter = nullptr;
    ui::CorrelationLamp* lamp = nullptr;
    juce::ComboBox* presetBox = nullptr;
    juce::Label* autoLabel = nullptr;
    juce::Label* hintLabel = nullptr;
    juce::Label* latencyLabel = nullptr;
    juce::TextButton* abButtons[2] = {};
    juce::TextButton* viewButtons[2] = {};
    juce::TextButton* undoButton = nullptr;
    juce::TextButton* redoButton = nullptr;

    // Controles que solo se ven en un modo: [grupo] -> componentes.
    enum Group { envelopeTools, scopeTools, audioTrigger, midiTrigger, syncTrigger, adaptiveGroup, spectraGroup, ringGroup, limiterGroup, softGroup, clipGroup,
                 interactionOff, ceilingOn, numGroups };
    std::array<std::vector<juce::Component*>, numGroups> groups;
    int lastStage = -1, tick = 0;
    ui::Playhead* playhead = nullptr;
    juce::uint64 lastParamKey = 0;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (ApeScapeEditor)
};
