// Ventana de apeSCape. Todo se dibuja sobre un lienzo de tamaño fijo (1200 x 780) que se escala entero:
// así nada se deforma al redimensionar ni con el escalado de pantalla de Windows o macOS.
#pragma once

#include "Views.h"
#include "Guide.h"
#include "SectionsView.h"

class ApeScapeEditor final : public juce::AudioProcessorEditor,
                             private juce::Timer
{
public:
    explicit ApeScapeEditor (ApeScapeProcessor&);
    ~ApeScapeEditor() override;

    void paint (juce::Graphics&) override;
    void resized() override;

    static constexpr int baseWidth = 1200, baseHeight = 780;
    /** Ancho más parecido al pedido con el que la ventana cabe entera (con su barra de título) en esa zona de pantalla. */
    static int widthThatFits (int wantedWidth, juce::Rectangle<int> screenArea);
    static constexpr int factoryIdBase = 10000;    // identificadores de los presets de fábrica en la lista

    // --- Ayuda: un tour de toda la ventana y una guía por sección (el "?" junto a cada título).
    enum Section { secHeader, secDisplay, secStages, secShapes, secTrigger, secAlign, secInteraction, secMultiband, secOutput, numSections };
    static juce::String sectionName (int section);
    void startTour (bool automatic = false);
    void startSectionGuide (int section);
    Guide& getGuide() noexcept { return guide; }
    juce::Button* getHelpDot (int section) const noexcept { return helpDots[(size_t) section]; }
    juce::Component& getCanvas() noexcept { return canvas; }

    /** "No volver a abrir el tour solo", para todas las instancias de este ordenador. */
    static bool tourDisabledEverywhere();
    static void setTourDisabledEverywhere (bool disabled);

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

    /** La proporción fija solo se impone al arrastrar la esquina. Si es el host quien da el tamaño (una pantalla más baja que
        la ventana, maximizada, acoplada), se acepta el hueco entero: encogerse dentro de él dejaría a la vista el fondo negro
        del envoltorio. El host sigue viendo la proporción (getFixedAspectRatio) para sus propios arrastres. */
    struct WindowLimits : juce::ComponentBoundsConstrainer
    {
        void resizeStart() override { dragging = true; }
        void resizeEnd() override   { dragging = false; }
        void checkBounds (juce::Rectangle<int>& bounds, const juce::Rectangle<int>& old, const juce::Rectangle<int>& limits,
                          bool top, bool left, bool bottom, bool right) override
        {
            if (dragging)
                ComponentBoundsConstrainer::checkBounds (bounds, old, limits, top, left, bottom, right);
        }
        bool dragging = false;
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

    void addHelpDot (int section, juce::Rectangle<int> panel, const juce::String& title, juce::Colour colour);
    void showHelpMenu();
    std::vector<Guide::Step> sectionSteps (int section);
    /** Lo que ocupa en el lienzo el control visible con ese identificador (el del parámetro, o uno propio); vacío si no se ve. */
    juce::Rectangle<int> areaOf (const juce::String& id) const;
    juce::Rectangle<int> areaOf (std::initializer_list<const char*> ids) const;
    juce::Rectangle<int> stageArea (const char* name) const;

    ApeScapeProcessor& proc;
    ApeLook look;
    Canvas canvas;
    WindowLimits windowLimits;
    juce::TooltipWindow tooltips { this, 600 };
    std::vector<std::unique_ptr<juce::Component>> owned, stageControls;
    std::unique_ptr<juce::FileChooser> chooser;

    ui::EnvelopeEditor* envelope = nullptr;
    ui::SectionsView* sectionsPanel = nullptr;
    juce::TextButton* sectionsOn = nullptr;
    juce::Label* sectionsHint = nullptr;
    ui::CrossoverView* crossover = nullptr;
    ui::MeterBar* kickMeter = nullptr;
    ui::MeterBar* outMeter = nullptr;
    ui::CorrelationLamp* lamp = nullptr;
    juce::ComboBox* presetBox = nullptr;
    juce::Label* autoLabel = nullptr;
    juce::Label* learnLabel = nullptr;
    juce::ComboBox* learnBars = nullptr;
    juce::TextButton* learnButton = nullptr;
    juce::TextButton* forgetButton = nullptr;
    juce::Label* hintLabel = nullptr;
    juce::Label* liveLabel = nullptr;
    juce::Label* latencyLabel = nullptr;
    juce::TextButton* abButtons[2] = {};
    juce::TextButton* viewButtons[3] = {};
    juce::TextButton* undoButton = nullptr;
    juce::TextButton* redoButton = nullptr;

    // Controles que solo se ven en un modo: [grupo] -> componentes.
    enum Group { envelopeTools, scopeTools, sectionTools, plotViews, audioTrigger, midiTrigger, syncTrigger, adaptiveGroup, spectraGroup, ringGroup, limiterGroup, softGroup, clipGroup,
                 interactionOff, ceilingOn, numGroups };
    std::array<std::vector<juce::Component*>, numGroups> groups;
    int lastStage = -1, tick = 0;
    ui::Playhead* playhead = nullptr;
    juce::uint64 lastParamKey = 0;

    juce::TextButton* helpButton = nullptr;
    std::array<juce::Button*, numSections> helpDots {};
    Guide guide;        // la última del lienzo: va por encima de todo

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (ApeScapeEditor)
};
