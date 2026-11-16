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

void listUntipped (juce::Component& root, juce::StringArray& missing)
{
    for (auto* c : root.getChildren())
    {
        const bool control = dynamic_cast<juce::Slider*> (c) != nullptr || dynamic_cast<juce::ComboBox*> (c) != nullptr || dynamic_cast<juce::Button*> (c) != nullptr;
        if (control && c->isVisible())
            if (auto* tip = dynamic_cast<juce::TooltipClient*> (c))
                if (tip->getTooltip().isEmpty())
                    missing.add (c->getName().isNotEmpty() ? c->getName() : juce::String (typeid (*c).name()));
        listUntipped (*c, missing);
    }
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

    std::unique_ptr<juce::AudioProcessorEditor> editor (processor.createEditor());
    editor->setVisible (true);
    editor->addToDesktop (0);
    check (editor->getWidth() == ApeScapeEditor::baseWidth && editor->getHeight() == ApeScapeEditor::baseHeight, "tamaño inicial",
           juce::String (editor->getWidth()) + " x " + juce::String (editor->getHeight()));

    // 1. Estado inicial: Sync, etapa 1 con la forma Clásica.
    play (processor, head, 0.3);
    snapshot (*editor, folder, "1_inicio");

    juce::StringArray missing;
    listUntipped (*editor, missing);
    check (missing.isEmpty(), "todos los controles visibles tienen explicación", missing.joinIntoString (", "));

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
