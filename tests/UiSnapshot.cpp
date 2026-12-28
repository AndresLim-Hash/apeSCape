// Abre la ventana del plugin sin DAW, le pasa audio de prueba para que el scope y los medidores tengan datos,
// y guarda capturas PNG de varios estados. También comprueba lo que solo existe con procesador y editor reales:
// que todos los controles tienen explicación, y que el estado (incluidas las formas personalizadas) se guarda y se carga.
// Uso: ApeUiSnapshot.exe <carpeta de salida>

#include "../src/plugin/PluginProcessor.h"
#include "../src/ui/PluginEditor.h"
#include "TestSignals.h"

#include <cstdio>

namespace
{
int failures = 0;

void check (bool ok, const juce::String& what, const juce::String& detail = {})
{
    std::printf ("[%s] %s  %s\n", ok ? "PASS" : "FAIL", what.toRawUTF8(), detail.toRawUTF8());
    failures += ok ? 0 : 1;
}

void wait (int ms) { juce::MessageManager::getInstance()->runDispatchLoopUntil (ms); }

struct Head final : juce::AudioPlayHead
{
    juce::int64 samples = 0;
    juce::Optional<PositionInfo> getPosition() const override
    {
        PositionInfo info;
        info.setBpm (120.0);
        info.setTimeInSamples (samples);
        info.setPpqPosition ((double) samples / 48000.0 * 2.0);
        info.setIsPlaying (true);
        return info;
    }
};

// Bajo con armónicos por la entrada y kick en el sidechain, durante `seconds`.
void play (ApeScapeProcessor& p, Head& head, double seconds)
{
    const double rate = 48000.0;
    const auto kick = testsignals::make ("kick", rate, seconds + 1.0).audio;
    juce::AudioBuffer<float> buffer (4, 512);
    juce::MidiBuffer midi;
    for (int start = 0; start + 512 <= (int) (seconds * rate); start += 512)
    {
        for (int i = 0; i < 512; ++i)
        {
            const double t = (double) (head.samples + i) / rate;
            const float bass = (float) (0.45 * std::sin (testsignals::twoPi * 55.0 * t) + 0.2 * std::sin (testsignals::twoPi * 110.0 * t)
                                        + 0.08 * std::sin (testsignals::twoPi * 880.0 * t));
            const float k = kick[(size_t) ((head.samples + i) % (juce::int64) kick.size())];
            buffer.setSample (0, i, bass);
            buffer.setSample (1, i, bass * 0.9f);
            buffer.setSample (2, i, k);
            buffer.setSample (3, i, k);
        }
        p.processBlock (buffer, midi);
        head.samples += 512;
    }
}

void snapshot (juce::Component& editor, const juce::File& folder, const juce::String& name, float scale = 1.0f)
{
    wait (250);
    const auto image = editor.createComponentSnapshot (editor.getLocalBounds(), true, scale);
    const auto file = folder.getChildFile (name + ".png");
    file.deleteFile();
    juce::FileOutputStream stream (file);
    juce::PNGImageFormat png;
    check (stream.openedOk() && png.writeImageToStream (image, stream), "captura " + name, juce::String (image.getWidth()) + " x " + juce::String (image.getHeight()));
}

void set (ApeScapeProcessor& p, const char* id, float value)
{
    if (auto* param = p.parameters.getParameter (id))
        param->setValueNotifyingHost (param->convertTo0to1 (value));
}

bool showing (juce::Component& c, juce::Component& root)
{
    for (auto* p = &c; p != nullptr && p != &root; p = p->getParentComponent())
        if (! p->isVisible())
            return false;
    return true;
}

// Todo lo que se puede tocar y no tiene explicación: mandos, listas, botones, la caja del valor de cada
// mando (lo que el ratón tiene debajo al apuntar al número) y las vistas propias (medidores, visor...).
void listUntipped (juce::Component& root, juce::Component& c, juce::StringArray& missing, const juce::Component* skip)
{
    for (auto* child : c.getChildren())
    {
        if (child == skip || ! showing (*child, root))
            continue;
        const bool control = dynamic_cast<juce::Slider*> (child) != nullptr || dynamic_cast<juce::ComboBox*> (child) != nullptr
                             || dynamic_cast<juce::Button*> (child) != nullptr || dynamic_cast<ui::MeterBar*> (child) != nullptr
                             || dynamic_cast<ui::CrossoverView*> (child) != nullptr || dynamic_cast<ui::CorrelationLamp*> (child) != nullptr
                             || dynamic_cast<ui::EnvelopeEditor*> (child) != nullptr
                             || (dynamic_cast<juce::Label*> (child) != nullptr && dynamic_cast<juce::Slider*> (&c) != nullptr);
        if (control)
            if (auto* tip = dynamic_cast<juce::TooltipClient*> (child))
                if (tip->getTooltip().trim().isEmpty())
                    missing.add (child->getComponentID().isNotEmpty() ? child->getComponentID()
                                 : child->getName().isNotEmpty() ? child->getName() : juce::String (typeid (*child).name()));
        listUntipped (root, *child, missing, skip);
    }
}

std::vector<float> allValues (ApeScapeProcessor& p)
{
    std::vector<float> values;
    for (auto* param : p.getParameters())
        values.push_back (param->getValue());
    return values;
}

// Recorre todos los pasos de la guía abierta: cada uno que señala algo tiene que encontrarlo en pantalla, y el
// bocadillo tiene que caber en la ventana sin tapar lo que explica. Devuelve los problemas, o nada.
juce::String walkGuide (ApeScapeEditor& editor, const juce::String& what)
{
    auto& guide = editor.getGuide();
    juce::StringArray problems;
    const auto inside = editor.getCanvas().getLocalBounds();
    for (int i = 0; i < guide.stepCount(); ++i)
    {
        guide.showStep (i);
        const auto& step = guide.step (i);
        const auto label = what + " " + juce::String (i + 1) + " (" + step.title + ")";
        if (step.title.isEmpty() || step.text.length() < 30)
            problems.add (label + ": sin texto");
        if (step.target && guide.targetArea().isEmpty())
            problems.add (label + ": su control no se ve");
        const auto bubble = guide.bubbleArea();
        if (! inside.toFloat().contains (bubble))
            problems.add (label + ": el bocadillo se sale");
        if (! guide.spotArea().isEmpty() && bubble.intersects (guide.spotArea()))
            problems.add (label + ": el bocadillo tapa el control");
        // Visto en la ventana real (escalada): el bocadillo también dentro.
        const auto onScreen = editor.getLocalArea (&guide, bubble.getSmallestIntegerContainer());
        if (! editor.getLocalBounds().expanded (2).contains (onScreen))
            problems.add (label + ": fuera de la ventana escalada");
    }
    return problems.joinIntoString ("; ");
}
}

int main (int argc, char* argv[])
{
    juce::ScopedJuceInitialiser_GUI init;
    std::setvbuf (stdout, nullptr, _IONBF, 0);
    const juce::File folder (argc > 1 ? juce::String::fromUTF8 (argv[1]) : juce::File::getCurrentWorkingDirectory().getFullPathName());
    folder.createDirectory();

    ApeScapeProcessor processor;
    Head head;
    processor.setPlayHead (&head);
    processor.enableAllBuses();
    processor.setRateAndBufferSizeDetails (48000.0, 512);
    processor.prepareToPlay (48000.0, 512);
    play (processor, head, 6.0);

    check (! processor.tourShown, "una instancia nueva no ha visto el tour");
    const bool tourNever = ApeScapeEditor::tourDisabledEverywhere();
    std::unique_ptr<juce::AudioProcessorEditor> editor (processor.createEditor());
    auto& ape = *dynamic_cast<ApeScapeEditor*> (editor.get());
    auto& guide = ape.getGuide();
    editor->setVisible (true);
    editor->addToDesktop (0);
    // El tamaño inicial es el normal, o el mayor que quepa entero en la pantalla.
    {
        const auto* display = juce::Desktop::getInstance().getDisplays().getPrimaryDisplay();
        const auto screen = display != nullptr ? display->userBounds.toNearestInt() : juce::Rectangle<int>();
        check (editor->getWidth() == ApeScapeEditor::widthThatFits (ApeScapeEditor::baseWidth, screen)
                   && std::abs (editor->getHeight() * ApeScapeEditor::baseWidth - editor->getWidth() * ApeScapeEditor::baseHeight) <= ApeScapeEditor::baseWidth,
               "tamaño inicial: cabe en la pantalla y con su proporción", juce::String (editor->getWidth()) + " x " + juce::String (editor->getHeight())
                   + " en una pantalla de " + screen.toString());
        using Area = juce::Rectangle<int>;
        const auto fit = [] (int wanted, Area area) { return ApeScapeEditor::widthThatFits (wanted, area); };
        check (fit (1200, { 0, 0, 1920, 1040 }) == 1200 && fit (1200, { 0, 0, 1280, 680 }) == 984 && fit (2400, { 0, 0, 1920, 1040 }) == 1538
                   && fit (1200, { 0, 0, 640, 400 }) == 600 && fit (900, { 0, 0, 1280, 680 }) == 900 && fit (1200, {}) == 1200,
               "tamaño que cabe: 1080p, 4K al 300 %, pantalla mínima y sin pantalla");
    }

    // El host impone un hueco con otra proporción (pantalla baja, maximizada, acoplada): el editor lo ocupa entero, sin fondo
    // negro del envoltorio a la vista, y el panel queda completo, centrado y con el fondo del plugin alrededor.
    for (const auto hole : { juce::Rectangle<int> (1200, 700), { 1280, 680 }, { 700, 900 }, { 1920, 1040 }, { 500, 300 }, { 1200, 780 } })
    {
        editor->setBoundsConstrained (hole);
        const auto panel = editor->getLocalArea (&ape.getCanvas(), ape.getCanvas().getLocalBounds().toFloat());
        const auto image = editor->createComponentSnapshot (editor->getLocalBounds(), true, 1.0f);
        int black = 0;
        for (int y = 0; y < image.getHeight(); ++y)
            for (const int x : { 0, image.getWidth() - 1 })
                black += image.getPixelAt (x, y).getBrightness() < 0.01f ? 1 : 0;
        const auto size = juce::String (hole.getWidth()) + " x " + juce::String (hole.getHeight());
        check (editor->getLocalBounds() == hole, "hueco del host " + size + ": la ventana lo ocupa entero", editor->getLocalBounds().toString());
        check (hole.toFloat().expanded (1.0f).contains (panel) && std::abs (panel.getCentreX() - (float) hole.getWidth() * 0.5f) <= 1.0f
                   && std::abs (panel.getCentreY() - (float) hole.getHeight() * 0.5f) <= 1.0f
                   && (panel.getWidth() > (float) hole.getWidth() - 2.0f || panel.getHeight() > (float) hole.getHeight() - 2.0f) && black == 0,
               "hueco del host " + size + ": panel entero, centrado y sin negro", panel.toString() + ", píxeles negros en los lados: " + juce::String (black));
        if (hole.getHeight() == 700)
            snapshot (*editor, folder, "hueco_1200x700");
    }

    // 0. Ayuda. El tour se abre solo en la primera apertura de una instancia nueva.
    const auto valuesBefore = allValues (processor);
    wait (700);
    if (tourNever)
        std::printf ("[AVISO] en este ordenador está marcado \"no volver a abrir el tour solo\": no se comprueba la apertura automática\n");
    else
    {
        check (guide.isRunning() && guide.tourName() == "Tour de apeSCape", "el tour se abre solo la primera vez");
        check (guide.dontShowButton().isVisible(), "el tour automático ofrece no volver a abrirse solo");
    }
    if (! guide.isRunning())
        ape.startTour();
    check (processor.tourShown, "abrir el tour lo marca como visto en la instancia");
    check (guide.stepCount() == 14, "el tour tiene 14 pasos", juce::String (guide.stepCount()));
    guide.showStep (1);
    snapshot (*editor, folder, "0_tour");
    const auto tourProblems = walkGuide (ape, "tour");
    check (tourProblems.isEmpty(), "cada paso del tour encuentra su control y su bocadillo cabe sin taparlo", tourProblems);

    // Adelante, atrás, progreso y cierre.
    guide.showStep (0);
    check (! guide.backButton().isEnabled(), "en el primer paso no se puede ir atrás");
    guide.nextButton().triggerClick();
    wait (50);
    check (guide.currentStep() == 1 && guide.backButton().isEnabled(), "Siguiente avanza un paso");
    guide.backButton().triggerClick();
    wait (50);
    check (guide.currentStep() == 0, "Anterior vuelve atrás");
    guide.keyPressed (juce::KeyPress (juce::KeyPress::rightKey));
    check (guide.currentStep() == 1, "la flecha derecha avanza");
    guide.showStep (guide.stepCount() - 1);
    check (guide.nextButton().getButtonText() == "Terminar", "el último paso ofrece Terminar");
    guide.nextButton().triggerClick();
    wait (50);
    check (! guide.isRunning(), "Terminar cierra el tour");
    ape.startTour();
    check (guide.isRunning() && guide.currentStep() == 0 && ! guide.dontShowButton().isVisible(),
           "el tour se puede repetir desde la ayuda (desde el principio y sin la casilla de no volver a mostrar)");
    guide.keyPressed (juce::KeyPress (juce::KeyPress::escapeKey));
    check (! guide.isRunning(), "Esc cierra el tour");

    // Una guía por sección, con su "?" visible y explicado, en todos los modos que cambian lo que se ve.
    {
        juce::StringArray dotProblems;
        for (int s = 0; s < ApeScapeEditor::numSections; ++s)
        {
            auto* dot = ape.getHelpDot (s);
            if (dot == nullptr || ! dot->isShowing() || dot->getTooltip().isEmpty())
                dotProblems.add (ApeScapeEditor::sectionName (s));
        }
        check (dotProblems.isEmpty(), "cada sección tiene su ? visible y con explicación", dotProblems.joinIntoString (", "));

        // Un "?" no tapa ningún control.
        juce::StringArray overlaps;
        for (int s = 1; s < ApeScapeEditor::numSections; ++s)
            for (auto* c : ape.getCanvas().getChildren())
                if (c != ape.getHelpDot (s) && c != &guide && c->isVisible() && dynamic_cast<Panel*> (c) == nullptr
                    && c->getBounds().intersects (ape.getHelpDot (s)->getBounds()))
                    overlaps.add (ApeScapeEditor::sectionName (s) + " / " + c->getComponentID());
        check (overlaps.isEmpty(), "los ? no tapan ningún control", overlaps.joinIntoString (", "));

        juce::StringArray guideProblems;
        int guides = 0;
        const auto all = [&] (const juce::String& setting)
        {
            for (int s = 0; s < ApeScapeEditor::numSections; ++s)
            {
                if (s == 0)
                    ape.startSectionGuide (s);          // el ? de la cabecera abre un menú; su guía está en él
                else
                    ape.getHelpDot (s)->triggerClick();
                wait (20);
                if (! guide.isRunning() || guide.stepCount() < 2)
                    guideProblems.add (setting + " " + ApeScapeEditor::sectionName (s) + ": no se abre o tiene menos de 2 pasos");
                if (const auto p = walkGuide (ape, setting + " " + ApeScapeEditor::sectionName (s)); p.isNotEmpty())
                    guideProblems.add (p);
                ++guides;
                if (s > 0)
                {
                    ape.getHelpDot (s)->triggerClick();     // el mismo "?" la cierra
                    wait (20);
                    if (guide.isRunning())
                        guideProblems.add (setting + " " + ApeScapeEditor::sectionName (s) + ": su ? no la cierra");
                }
                guide.stop();
            }
        };
        for (int mode = 0; mode < 3; ++mode)
            for (int interaction = 0; interaction < 4; ++interaction)
            {
                set (processor, "trigger_mode", (float) mode);
                set (processor, "interaction", (float) interaction);
                set (processor, "ceil_mode", (float) ((mode + interaction) % 4));
                processor.scopeView = interaction == 3;
                processor.sectionsView = interaction == 1;
                processor.selectedStage = (mode + interaction) % 4;
                wait (80);
                all ("disparo " + juce::String (mode) + ", interacción " + juce::String (interaction) + ", ceiling " + juce::String ((mode + interaction) % 4)
                     + (processor.scopeView ? ", scope" : "") + ":");
            }
        check (guideProblems.isEmpty(), "las " + juce::String (guides) + " guías de sección (9 secciones en 12 combinaciones de modos) encuentran cada control",
               guideProblems.joinIntoString ("; "));

        set (processor, "trigger_mode", 2.0f);
        set (processor, "interaction", 2.0f);
        processor.scopeView = processor.sectionsView = false;
        processor.selectedStage = 0;
        wait (80);
        ape.startSectionGuide (ApeScapeEditor::secTrigger);
        guide.showStep (2);
        snapshot (*editor, folder, "0_guia_disparo_audio");
        guide.stop();
    }

    // A otras escalas el tour sigue a sus controles y cabe en la ventana.
    for (const int percent : { 50, 75, 150, 200 })
    {
        editor->setSize (ApeScapeEditor::baseWidth * percent / 100, ApeScapeEditor::baseHeight * percent / 100);
        wait (50);
        ape.startTour();
        const auto p = walkGuide (ape, juce::String (percent) + " %");
        check (p.isEmpty(), "tour al " + juce::String (percent) + " %: cada paso cabe y señala su control", p);
        if (percent == 75)
        {
            guide.showStep (4);
            snapshot (*editor, folder, "0_tour_75");
        }
        guide.stop();
    }
    editor->setSize (ApeScapeEditor::baseWidth, ApeScapeEditor::baseHeight);
    wait (50);

    // La ayuda no toca el sonido: tras abrir y recorrer todo, los parámetros que no cambió la prueba siguen igual.
    {
        set (processor, "trigger_mode", 0.0f);
        set (processor, "interaction", 0.0f);
        set (processor, "ceil_mode", 0.0f);
        wait (50);
        const auto valuesAfter = allValues (processor);
        juce::String changed;
        for (size_t i = 0; i < valuesAfter.size(); ++i)
            if (std::abs (valuesAfter[i] - valuesBefore[i]) > 1.0e-6f)
                changed << processor.getParameters()[(int) i]->getName (40) << " ";
        check (changed.isEmpty(), "abrir y recorrer el tour y las guías no cambia ningún parámetro", changed);
    }

    // Con la guía abierta el audio sigue: procesar mientras está abierta no cambia nada respecto a no tenerla.
    {
        ape.startSectionGuide (ApeScapeEditor::secStages);
        play (processor, head, 0.5);
        check (guide.isRunning(), "la guía sigue abierta mientras suena el audio");
        guide.stop();
    }

    // El tour visto es de la instancia: se guarda con el proyecto y no se repite.
    {
        juce::MemoryBlock saved;
        processor.getStateInformation (saved);
        auto restoredOwner = std::make_unique<ApeScapeProcessor>();
        auto& restored = *restoredOwner;
        restored.setStateInformation (saved.getData(), (int) saved.getSize());
        check (restored.tourShown, "guardar y abrir el proyecto conserva que el tour ya se vio");

        auto freshOwner = std::make_unique<ApeScapeProcessor>();
        auto& fresh = *freshOwner;
        juce::MemoryBlock freshState;
        fresh.getStateInformation (freshState);
        auto duplicateOwner = std::make_unique<ApeScapeProcessor>();
        auto& duplicate = *duplicateOwner;
        duplicate.setStateInformation (freshState.getData(), (int) freshState.getSize());
        check (! duplicate.tourShown, "una instancia que aún no lo ha visto lo sigue sin ver al guardarse y abrirse");

        auto oldState = juce::ValueTree::fromXml (*juce::AudioProcessor::getXmlFromBinary (freshState.getData(), (int) freshState.getSize()));
        oldState.removeProperty ("tourShown", nullptr);
        juce::MemoryBlock oldBlock;
        juce::AudioProcessor::copyXmlToBinary (*oldState.createXml(), oldBlock);
        auto oldOwner = std::make_unique<ApeScapeProcessor>();
        auto& old = *oldOwner;
        old.setStateInformation (oldBlock.getData(), (int) oldBlock.getSize());
        check (old.tourShown, "un proyecto de antes de la ayuda no abre el tour (no es una instancia nueva)");

        processor.loadFactoryPreset (3);
        processor.switchAb (1);
        processor.switchAb (0);
        processor.resetToDefaults();
        check (processor.tourShown, "presets, A/B e INIT no vuelven a mostrar el tour");

        std::unique_ptr<juce::AudioProcessorEditor> second (restored.createEditor());
        second->setVisible (true);
        second->addToDesktop (0);
        wait (700);
        check (! dynamic_cast<ApeScapeEditor*> (second.get())->getGuide().isRunning(), "al volver a abrir la ventana el tour no se repite");
        second.reset();
    }

    // 1. Estado inicial: Sync, etapa 1 con la forma Clásica.
    play (processor, head, 0.3);
    snapshot (*editor, folder, "1_inicio");

    juce::StringArray missing;
    listUntipped (*editor, *editor, missing, &guide);
    check (missing.isEmpty(), "todos los controles visibles tienen explicación (también el número de cada mando)", missing.joinIntoString (", "));
    {
        // Y en los otros modos, con sus controles propios.
        juce::StringArray missingModes;
        for (int mode = 1; mode < 3; ++mode)
            for (int other = 1; other < 4; ++other)
            {
                set (processor, "trigger_mode", (float) mode);
                set (processor, "interaction", (float) other);
                set (processor, "ceil_mode", (float) other);
                processor.scopeView = other == 2;
                wait (80);
                listUntipped (*editor, *editor, missingModes, &guide);
            }
        missingModes.removeDuplicates (false);
        check (missingModes.isEmpty(), "en todos los modos, todos los controles tienen explicación", missingModes.joinIntoString (", "));
        set (processor, "trigger_mode", 0.0f);
        set (processor, "interaction", 0.0f);
        set (processor, "ceil_mode", 0.0f);
        processor.scopeView = false;
        wait (80);
    }

    // 2. Forma personalizada en la etapa 2, con la etapa 1 de fondo.
    processor.setCustomShape (1, ape::Shape ({ { 0.0f, 1.0f, 0.0f }, { 0.125f, 0.25f, 0.5f }, { 0.375f, 0.9f, 0.0f }, { 0.5f, 0.45f, -0.4f }, { 0.8125f, 1.0f, 0.0f }, { 1.0f, 1.0f, 0.0f } }));
    set (processor, "s2_on", 1.0f);
    set (processor, "s2_mix", 70.0f);
    set (processor, "s2_shape", (float) ape::customShapeIndex);
    set (processor, "s2_rate", 8.0f);
    processor.selectedStage = 1;
    play (processor, head, 2.0);
    snapshot (*editor, folder, "2_forma_personalizada");

    // 3. Disparo por audio, Spectra, True Multiband y limitador.
    processor.selectedStage = 0;
    set (processor, "trigger_mode", 2.0f);
    set (processor, "interaction", 2.0f);
    set (processor, "mb_on", 1.0f);
    set (processor, "ceil_mode", 1.0f);
    set (processor, "mono_on", 1.0f);
    play (processor, head, 2.0);
    snapshot (*editor, folder, "3_audio_spectra_multibanda");

    // 4. Scope.
    processor.scopeView = true;
    play (processor, head, 2.0);
    snapshot (*editor, folder, "4_scope");

    // 5. MIDI, RingMod y clip suave, al 150 % (comprueba que el escalado no deforma nada).
    processor.scopeView = false;
    set (processor, "trigger_mode", 1.0f);
    set (processor, "interaction", 3.0f);
    set (processor, "ceil_mode", 2.0f);
    editor->setSize (ApeScapeEditor::baseWidth * 3 / 2, ApeScapeEditor::baseHeight * 3 / 2);
    play (processor, head, 0.5);
    snapshot (*editor, folder, "5_midi_ringmod_150");
    check (std::abs ((double) editor->getWidth() / editor->getHeight() - (double) ApeScapeEditor::baseWidth / ApeScapeEditor::baseHeight) < 0.01, "la ventana conserva la proporción al redimensionar");
    editor->setSize (ApeScapeEditor::baseWidth, ApeScapeEditor::baseHeight);

    // 7. Kick de Live con un MASTER LINK simulado.
    set (processor, "interaction", 0.0f);
    set (processor, "ceil_mode", 0.0f);
    set (processor, "mb_on", 0.0f);
    {
        auto* hold = editor->findChildWithID ("nada");
        std::function<juce::Component* (juce::Component&, const juce::String&)> find = [&] (juce::Component& c, const juce::String& id) -> juce::Component*
        {
            for (auto* child : c.getChildren())
                if (child->getComponentID() == id)
                    return child;
                else if (auto* deeper = find (*child, id))
                    return deeper;
            return nullptr;
        };
        auto* text = dynamic_cast<juce::Label*> (find (*editor, "live-hint"));
        hold = find (*editor, "midi_hold");
        wait (150);
        check (text != nullptr && text->isVisible() && text->getText().startsWith ("Dispara con cada nota"), "MIDI: dice que dispara con las notas");
        set (processor, "midi_live", 1.0f);
        wait (150);
        check (text->getText().startsWith ("Falta MASTER LINK") && hold->isEnabled(), "Kick de Live sin dispositivo: lo dice", text->getText());
        snapshot (*editor, folder, "7_kick_de_live_falta");
        const auto message = [&] (const std::string& address, const std::string& types, std::initializer_list<int> numbers, const std::string& last)
        {
            std::string m;
            const auto add = [&] (const std::string& t) { m += t; m.append (4 - t.size() % 4, '\0'); };
            add (address);
            add ("," + types);
            for (const int n : numbers)
                for (int shift = 24; shift >= 0; shift -= 8)
                    m += (char) ((n >> shift) & 255);
            if (! last.empty() || types.back() == 's')
                add (last);
            return processor.link->handle (m.data(), m.size());
        };
        const bool sent = message ("/ml/key", "iiiiis", { 1, 77, 1, 0, 2741 }, "mayor") && message ("/ml/play", "iiiiiiis", { 1, 77, 1, 0, 0, 0, 4 }, "");
        wait (150);
        check (text->getText().startsWith ("Elige en MASTER LINK"), "Kick de Live sin pista: lo dice", juce::String ((int) sent) + " " + text->getText());
        message ("/ml/pattern", "iiiiiiiiiiiiii", { 1, 77, 1, 1, 4, 0, 0, 127, 1, 110, 2, 127, 3, 110 }, {});
        message ("/ml/play", "iiiiiiis", { 1, 77, 1, 1, 0, 0, 4 }, juce::String::fromUTF8 ("Bombo").toStdString());
        play (processor, head, 1.0);
        message ("/ml/key", "iiiiis", { 1, 77, 1, 0, 2741 }, "mayor");
        wait (150);
        check (text->getText().contains ("Bombo") && ! hold->isEnabled(), "Kick de Live: dice la pista que sigue, y Mantener nota se apaga", text->getText());
        snapshot (*editor, folder, "7_kick_de_live");
        set (processor, "midi_live", 0.0f);
        wait (150);
        check (hold->isEnabled(), "al apagarlo, Mantener nota vuelve");
    }

    // 8. Secciones con un MASTER LINK simulado.
    {
        const auto send = [&] (int kind, int revision, const std::vector<std::pair<float, juce::String>>& items)
        {
            std::string m, types = ",iiiiii", data;
            const auto add = [] (std::string& to, const std::string& t) { to += t; to.append (4 - t.size() % 4, '\0'); };
            const auto four = [&data] (juce::uint32 v) { for (int shift = 24; shift >= 0; shift -= 8) data += (char) ((v >> shift) & 255); };
            for (const int v : { 1, 77, revision, kind, (int) items.size(), 0 })
                four ((juce::uint32) v);
            for (const auto& [beat, name] : items)
            {
                juce::uint32 bits;
                std::memcpy (&bits, &beat, 4);
                four (bits);
                add (data, name.toStdString());
                types += "fs";
            }
            add (m, "/ml/sections");
            add (m, types);
            m += data;
            return processor.link->handle (m.data(), m.size());
        };
        std::function<juce::Component* (juce::Component&, const juce::String&)> find = [&] (juce::Component& c, const juce::String& id) -> juce::Component*
        {
            for (auto* child : c.getChildren())
                if (child->getComponentID() == id)
                    return child;
                else if (auto* deeper = find (*child, id))
                    return deeper;
            return nullptr;
        };
        send (0, 900, {});
        dynamic_cast<juce::Button*> (find (*editor, "view-sections"))->triggerClick();
        wait (200);
        snapshot (*editor, folder, "8_secciones_vacia");
        const auto u = [] (const char* t) { return juce::String::fromUTF8 (t); };
        const auto now = (float) processor.scope.playPosition.load();
        send (0, 901, { { 0.0f, "Intro" }, { 4.0f, "Estrofa" }, { std::floor (now) - 1.0f, "Estribillo" }, { now + 32.0f, "Estrofa" }, { now + 64.0f, "Puente" }, { now + 96.0f, "Estribillo" }, { now + 128.0f, "Final" } });
        dynamic_cast<juce::Button*> (find (*editor, "sections-on"))->triggerClick();
        wait (200);
        auto* panel = dynamic_cast<ui::SectionsView*> (find (*editor, "sections"));
        check (panel != nullptr && panel->isVisible() && panel->numColumns() == 5 && processor.getSections().on, "Secciones: una columna por nombre", juce::String (panel->numColumns()));

        // Arrastrar la segunda columna hacia abajo, como con el ratón, y doble clic.
        juce::StringArray missing;
        const auto column = panel->getWidth() * 3 / 10;
        auto* target = panel->getComponentAt (column, 60);
        const auto amount = [&] (const char* name) { for (const auto& r : processor.getSections().rows) if (r.id.name == name) return r.amount; return -1.0f; };
        const auto mouse = [&] (float x, float y, float downY, int clicks)
        {
            const auto t = juce::Time::getCurrentTime();
            return juce::MouseEvent (juce::Desktop::getInstance().getMainMouseSource(), { x, y }, juce::ModifierKeys::leftButtonModifier, juce::MouseInputSource::defaultPressure,
                                     0.0f, 0.0f, 0.0f, 0.0f, target, target, t, { x, downY }, t, clicks, y != downY);
        };
        const auto x = (float) target->getLocalPoint (panel, juce::Point<int> (column, 60)).x;
        target->mouseDown (mouse (x, 60.0f, 60.0f, 1));
        target->mouseDrag (mouse (x, 160.0f, 60.0f, 1));
        target->mouseUp (mouse (x, 160.0f, 60.0f, 1));
        const float dragged = amount ("Estrofa");
        check (dragged > 0.2f && dragged < 0.7f && amount ("Estribillo") == 1.0f, "Secciones: arrastrar abajo baja solo esa", juce::String (dragged, 2));
        target->mouseDoubleClick (mouse (x, 60.0f, 60.0f, 2));
        check (amount ("Estrofa") == 1.0f, "Secciones: doble clic vuelve al 100 %");
        processor.setSectionAmount ({ "Intro", false, -1 }, 0.3f, true);
        processor.setSectionAmount ({ "Estrofa", false, -1 }, 0.55f, true);
        processor.setSectionAmount ({ "Puente", false, -1 }, 0.0f, true);
        processor.setSectionAmount ({ "Final", false, -1 }, 0.8f, true);
        wait (150);
        listUntipped (*editor, *editor, missing, &guide);
        check (missing.isEmpty(), "Secciones: todo tiene explicación", missing.joinIntoString (", "));
        snapshot (*editor, folder, "8_secciones");
        dynamic_cast<juce::Button*> (find (*editor, "view-envelope"))->triggerClick();
        wait (150);
        check (! panel->isVisible() && find (*editor, "envelope")->isVisible(), "ENVOLVENTE vuelve a su vista");
        snapshot (*editor, folder, "8_secciones_desde_envolvente");
        dynamic_cast<juce::Button*> (find (*editor, "view-sections"))->triggerClick();
        std::vector<std::pair<float, juce::String>> many;
        for (int i = 0; i < 24; ++i)
            many.push_back ({ (float) (i * 16), u ("Sección larga ") + juce::String (i + 1) });
        send (0, 902, many);
        wait (200);
        snapshot (*editor, folder, "8_secciones_24");
        processor.setSectionsOn (false);
        processor.resetSectionAmounts();
        processor.sectionsView = false;
        wait (100);
    }

    // 6. Adaptive con Aprender grabando.
    set (processor, "trigger_mode", 0.0f);
    set (processor, "interaction", 1.0f);
    set (processor, "ceil_mode", 0.0f);
    processor.startLearning (8);
    play (processor, head, 1.0);
    wait (200);
    snapshot (*editor, folder, "6_adaptive_aprender");
    check (processor.getLearnReport().running, "Aprender: graba con el proyecto sonando");
    processor.cancelLearning();

    // Ratón sobre el editor de envolventes: añadir un punto, moverlo, borrarlo y deshacer.
    {
        processor.selectedStage = 2;
        set (processor, "s3_shape", (float) ape::customShapeIndex);
        processor.setCustomShape (2, ape::Shape());
        wait (100);
        ui::EnvelopeEditor* envelope = nullptr;
        std::function<void (juce::Component&)> find = [&] (juce::Component& c)
        {
            if (auto* e = dynamic_cast<ui::EnvelopeEditor*> (&c))
                envelope = e;
            for (auto* child : c.getChildren())
                find (*child);
        };
        find (*editor);
        check (envelope != nullptr, "el editor de envolventes existe");
        if (envelope != nullptr)
        {
            const auto mouse = [&] (juce::Point<float> pos, juce::Point<float> down, juce::ModifierKeys mods)
            {
                const auto now = juce::Time::getCurrentTime();
                return juce::MouseEvent (juce::Desktop::getInstance().getMainMouseSource(), pos, mods, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f,
                                         envelope, envelope, now, down, now, 1, pos != down);
            };
            const auto left = juce::ModifierKeys (juce::ModifierKeys::leftButtonModifier), right = juce::ModifierKeys (juce::ModifierKeys::rightButtonModifier);
            const auto area = envelope->getLocalBounds().toFloat().reduced (14.0f, 12.0f);
            const juce::Point<float> click (area.getX() + area.getWidth() * 0.5f, area.getY() + area.getHeight() * 0.5f);
            const juce::Point<float> moved (area.getX() + area.getWidth() * 0.25f, area.getBottom());

            envelope->mouseDown (mouse (click, click, left));
            envelope->mouseUp (mouse (click, click, left));
            auto points = processor.getCustomShape (2).getPoints();
            check (points.size() == 3 && std::abs (points[1].x - 0.5f) < 0.01f && std::abs (points[1].y - 0.5f) < 0.01f, "clic en el editor: añade un punto donde se pulsa (ajustado a la rejilla)",
                   juce::String (points.size()) + " puntos");

            envelope->mouseDown (mouse (click, click, left));
            envelope->mouseDrag (mouse (moved, click, left));
            envelope->mouseUp (mouse (moved, click, left));
            points = processor.getCustomShape (2).getPoints();
            check (points.size() == 3 && std::abs (points[1].x - 0.25f) < 0.01f && points[1].y < 0.01f, "arrastrar un punto lo mueve", juce::String (points[1].x, 3) + ", " + juce::String (points[1].y, 3));

            envelope->undo();
            points = processor.getCustomShape (2).getPoints();
            check (points.size() == 3 && std::abs (points[1].x - 0.5f) < 0.01f, "Deshacer devuelve el punto a su sitio");
            envelope->redo();
            check (std::abs (processor.getCustomShape (2).getPoints()[1].x - 0.25f) < 0.01f, "Rehacer repite el movimiento");

            envelope->mouseDown (mouse (moved, moved, right));
            check (processor.getCustomShape (2).getPoints().size() == 2, "clic derecho sobre un punto lo borra");
            envelope->resetShape();
            envelope->undo();
            check (processor.getCustomShape (2).getPoints().size() == 2, "Restablecer se puede deshacer");

            // Una forma de fábrica se convierte en personalizada con doble clic y conserva su dibujo.
            set (processor, "s3_shape", 0.0f);
            envelope->mouseDoubleClick (mouse (click, click, left));
            check ((int) processor.parameters.getRawParameterValue ("s3_shape")->load() == ape::customShapeIndex
                   && processor.getCustomShape (2).getPoints().size() == ape::factory::shape (0).getPoints().size(), "doble clic convierte una forma de fábrica en personalizada");
        }
    }

    // Estado: lo que guarda un proyecto se recupera igual, incluida la forma personalizada y la etapa elegida.
    processor.selectedStage = 1;
    juce::MemoryBlock saved;
    processor.getStateInformation (saved);
    const auto shapeBefore = ApeScapeProcessor::shapeToString (processor.getCustomShape (1));

    ApeScapeProcessor other;
    other.setStateInformation (saved.getData(), (int) saved.getSize());
    wait (100);
    bool same = true;
    juce::String different;
    for (int i = 0; i < processor.getParameters().size(); ++i)
        if (std::abs (processor.getParameters()[i]->getValue() - other.getParameters()[i]->getValue()) > 1.0e-6f)
        {
            same = false;
            different << processor.getParameters()[i]->getName (40) << " ";
        }
    check (same, "guardar y cargar el proyecto conserva todos los parámetros", different);
    check (ApeScapeProcessor::shapeToString (other.getCustomShape (1)) == shapeBefore && other.getCustomShape (1).getPoints().size() == 6,
           "guardar y cargar el proyecto conserva la forma personalizada", shapeBefore);
    check (other.selectedStage == 1, "guardar y cargar el proyecto conserva la etapa elegida");

    // Preset como texto: ida y vuelta.
    const auto xml = processor.getStateAsXml();
    other.resetToDefaults();
    check (other.setStateFromXml (xml) && ApeScapeProcessor::shapeToString (other.getCustomShape (1)) == shapeBefore, "un preset global se carga igual que se guardó");

    // A/B: cambiar a B, modificar, volver a A y recuperar A.
    const float mixA = processor.parameters.getRawParameterValue ("s1_mix")->load();
    processor.switchAb (1);
    set (processor, "s1_mix", 33.0f);
    processor.switchAb (0);
    wait (50);
    const float backA = processor.parameters.getRawParameterValue ("s1_mix")->load();
    processor.switchAb (1);
    wait (50);
    check (std::abs (backA - mixA) < 0.01f && std::abs (processor.parameters.getRawParameterValue ("s1_mix")->load() - 33.0f) < 0.01f, "A/B: cada lado recuerda sus ajustes");

    editor.reset();
    std::printf ("\n%s (%d fallos)\n", failures == 0 ? "TODO CORRECTO" : "HAY FALLOS", failures);
    return failures == 0 ? 0 : 1;
}
