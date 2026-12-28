// Ayuda de la ventana: el "?" de cada sección, el menú de ayuda, el tour y las guías por sección.
// Cada paso señala el control real del que habla, encontrado por su identificador (el del parámetro, o uno
// propio como "preset" o "envelope"), así que sigue a su control aunque cambie de etapa o de modo y a
// cualquier tamaño de ventana. La ayuda nunca cambia un parámetro: solo enseña.

#include "PluginEditor.h"
#include "Layout.h"

using ui::paramValue;
using ui::stageId;
using Theme::u8;
using namespace layout;

namespace
{
using R = juce::Rectangle<int>;
using Area = std::function<R()>;
Area fixedArea (R r) { return [r] { return r; }; }

juce::Colour sectionColour (int section)
{
    switch (section)
    {
        case ApeScapeEditor::secShapes:
        case ApeScapeEditor::secInteraction: return Theme::accent2;
        case ApeScapeEditor::secTrigger:
        case ApeScapeEditor::secOutput:      return Theme::good;
        case ApeScapeEditor::secAlign:       return Theme::violet;
        default:                             return Theme::accent;
    }
}

juce::File settingsFile()
{
    return juce::File::getSpecialLocation (juce::File::userDocumentsDirectory).getChildFile ("Blackpanda/apeSCape/ajustes.xml");
}

juce::File manualFile()
{
    return juce::File::getSpecialLocation (juce::File::globalApplicationsDirectory).getChildFile ("Blackpanda/apeSCape/Manual-apeSCape.pdf");
}
}

juce::String ApeScapeEditor::sectionName (int section)
{
    static const char* const names[numSections] = { "Cabecera", "Visor", "Etapas", "Formas", "Disparo", "Alineación", "Interacción", "True Multiband", "Salida" };
    return u8 (names[juce::jlimit (0, numSections - 1, section)]);
}

bool ApeScapeEditor::tourDisabledEverywhere()
{
    juce::PropertiesFile settings (settingsFile(), {});
    return settings.getBoolValue ("tourNever", false);
}

void ApeScapeEditor::setTourDisabledEverywhere (bool disabled)
{
    settingsFile().getParentDirectory().createDirectory();
    juce::PropertiesFile settings (settingsFile(), {});
    settings.setValue ("tourNever", disabled);
    settings.saveIfNeeded();
}

void ApeScapeEditor::addHelpDot (int section, R panel, const juce::String& title, juce::Colour colour)
{
    // Junto al título del panel; en el visor, que no tiene título, tras los botones de vista.
    const int x = title.isEmpty() ? panel.getRight() + 6
                                  : panel.getX() + 20 + (int) std::ceil (juce::GlyphArrangement::getStringWidth (Theme::caps (11.5f), title)) + 6;
    const int y = title.isEmpty() ? panel.getY() + 3 : panel.getY() + 7;
    auto& dot = put<HelpDot> (R (x, y, 18, 18), colour);
    dot.setComponentID ("help-" + juce::String (section));
    dot.setTooltip (u8 ("Guía de ") + sectionName (section) + u8 (": qué hace esta sección y cada uno de sus controles, paso a paso. "
                                                                 "No cambia ningún ajuste. Pulsa otra vez para cerrarla."));
    dot.onClick = [this, section]
    {
        if (guide.isRunning() && guide.tourName() == u8 ("Guía: ") + sectionName (section))
            guide.stop();
        else
            startSectionGuide (section);
    };
    helpDots[(size_t) section] = &dot;
}

void ApeScapeEditor::showHelpMenu()
{
    if (guide.isRunning())
    {
        guide.stop();
        return;
    }
    juce::PopupMenu menu;
    menu.addItem (1, "Tour de apeSCape");
    menu.addSectionHeader (u8 ("Guía de cada sección"));
    for (int s = 0; s < numSections; ++s)
        menu.addItem (10 + s, sectionName (s));
    menu.addSeparator();
    const auto manual = manualFile();
    menu.addItem (2, manual.existsAsFile() ? juce::String ("Manual (PDF)") : u8 ("Manual (PDF): lo instala el instalador"), manual.existsAsFile());
    menu.setLookAndFeel (&look);
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (helpButton), [this, manual] (int result)
    {
        if (result == 1)
            startTour();
        else if (result == 2)
            manual.startAsProcess();
        else if (result >= 10)
            startSectionGuide (result - 10);
    });
}

R ApeScapeEditor::areaOf (const juce::String& id) const
{
    std::function<juce::Component* (juce::Component&)> find = [&] (juce::Component& parent) -> juce::Component*
    {
        for (auto* c : parent.getChildren())
        {
            if (! c->isVisible() || c == &guide)
                continue;
            if (c->getComponentID() == id)
                return c;
            if (auto* inside = find (*c))
                return inside;
        }
        return nullptr;
    };
    auto* found = find (const_cast<Canvas&> (canvas));
    return found != nullptr ? canvas.getLocalArea (found, found->getLocalBounds()) : R();
}

R ApeScapeEditor::areaOf (std::initializer_list<const char*> ids) const
{
    R all;
    for (const auto* id : ids)
        if (const auto r = areaOf (juce::String (id)); ! r.isEmpty())
            all = all.isEmpty() ? r : all.getUnion (r);
    return all;
}

R ApeScapeEditor::stageArea (const char* name) const { return areaOf (stageId (proc.selectedStage, name)); }

namespace
{
// Lo que ocupan juntos varios controles visibles (los ocultos no cuentan).
Area unionOf (std::function<R (const juce::String&)> lookup, std::vector<juce::String> list)
{
    return [lookup = std::move (lookup), list = std::move (list)]
    {
        R all;
        for (const auto& id : list)
            if (const auto r = lookup (id); ! r.isEmpty())
                all = all.isEmpty() ? r : all.getUnion (r);
        return all;
    };
}
}

void ApeScapeEditor::startTour (bool automatic)
{
    proc.tourShown = true;
    using Step = Guide::Step;
    const auto ids = [this] (std::vector<juce::String> list) { return unionOf ([this] (const juce::String& id) { return areaOf (id); }, std::move (list)); };

    std::vector<Step> steps {
        { u8 ("Bienvenido a apeSCape"),
          u8 ("apeSCape baja el bajo (o cualquier sonido de la pista) cada vez que suena el kick, con hasta cuatro etapas de ducking en serie, "
              "para que los dos no se pisen. En un minuto verás dónde está cada cosa.\n\nLa guía no cambia ningún ajuste. Esc la cierra; las flechas avanzan."), {} },
        { "Presets", u8 ("53 presets de fábrica por categorías (bombeo, multietapa, kick real, MIDI, multibanda…) y los tuyos. "
                         "Guardar crea uno nuevo; el botón ⋯ los renombra, importa y exporta, y cambia el tamaño de la ventana."),
          ids ({ "preset", "preset-save", "preset-menu" }), {}, u8 ("abre un preset de Bombeo y pon play en tu DAW.") },
        { u8 ("Comparación A/B"), u8 ("Dos versiones completas del plugin. Pulsa A o B para pasar de una a otra; A→B copia la que oyes en la otra. "
                                       "Así comparas dos ajustes sin perder ninguno."), ids ({ "ab-a", "ab-b", "ab-copy" }) },
        { "Visor", u8 ("ENVOLVENTE dibuja la forma de la etapa elegida a lo largo de su ciclo: arriba el bajo suena entero, abajo queda en silencio. "
                       "Detrás se ven el kick y la salida. SCOPE muestra la señal real tras las cuatro etapas."), fixedArea (displayArea) },
        { "Secciones", u8 ("Más sidechain en el estribillo y menos en la estrofa, sin dibujar automatización. En esta vista, cada sección de tu canción tiene su cantidad: "
                           "los localizadores de Arrangement y las escenas de Session."), ids ({ "view-sections" }), {},
          u8 ("necesita Ableton Live con MASTER LINK en una pista MIDI. Viene apagado: se enciende con Por sección.") },
        { "Etapas", u8 ("Cuatro etapas en serie, cada una con su color. Pulsa un número para editarla; su punto la enciende o la apaga. "
                        "Mix decide cuánto baja, División cuánto dura su ciclo, y Posición y Curva lo afinan."), fixedArea (stagePanel), {},
          u8 ("etapa 1 al 100 % con 1/4 para el bombeo clásico de un 4/4.") },
        { "Formas", u8 ("12 formas de fábrica y una Personalizada por etapa. Pulsar una la asigna a la etapa elegida. "
                        "Editar copia la de fábrica para retocarla punto a punto en el visor."), fixedArea (shapePanel) },
        { "Disparo", u8 ("Qué marca el momento del ducking. Sync: el tempo del DAW. MIDI: las notas que reciba el plugin. "
                         "Audio: los golpes del kick que llegan al sidechain."), fixedArea (triggerPanel), {},
          u8 ("Sync no necesita nada más. Para Audio, envía el kick a la entrada de sidechain del plugin desde tu DAW. En Ableton Live, "
              "con MASTER LINK, MIDI puede seguir tu pista de bombo sin conectar nada.") },
        { u8 ("Alineación"), u8 ("Pone el bajo en fase con el kick para que sus graves sumen en lugar de cancelarse: retraso, giro de fase, "
                                 "polaridad y un Auto que lo mide por ti. La luz indica si suman o se cancelan."), fixedArea (alignPanel) },
        { u8 ("Interacción"), u8 ("Tres maneras más de hacer sitio al kick, una a la vez: Adaptive corrige la fase nota a nota, "
                                  "Spectra baja el bajo solo en las frecuencias del kick y RingMod lo modula con el kick."), fixedArea (interactionPanel) },
        { "True Multiband", u8 ("Divide el bajo en graves, medios y agudos: la etapa 1 actúa sobre los graves, la 2 sobre los medios, la 3 sobre "
                                "los agudos y la 4 sobre todo. Así el sub se aparta del kick y el resto respira."), fixedArea (multibandPanel) },
        { "Salida", u8 ("Lo que pasa después de las etapas: sobre qué parte del estéreo actúa el ducking, la mezcla con la señal original, el nivel, "
                        "la anchura, el Mono Maker y el Ceiling, que mantiene los picos bajo el techo."), fixedArea (outputPanel) },
        { "Medidores y latencia", u8 ("KICK muestra lo que llega al sidechain: si no se mueve, el kick no está llegando. SALIDA es el pico real de la "
                                      "salida. A la izquierda, la latencia que el plugin declara al DAW (el DAW la compensa)."),
          ids ({ "latency", "meter-kick", "meter-out" }) },
        { u8 ("Más ayuda"), u8 ("Cada sección tiene un ? junto a su título con una guía de sus controles. Deja el ratón quieto sobre cualquier "
                                "control para ver qué hace y qué significan sus valores; doble clic en un mando lo devuelve a su valor inicial. "
                                "Este botón ? vuelve a abrir el tour, las guías y el manual."),
          ids ({ "help" }) } };

    guide.start (std::move (steps), "Tour de apeSCape", Theme::accent, automatic);
    guide.onFinished = [] (bool never)
    {
        if (never)
            setTourDisabledEverywhere (true);
    };
}

void ApeScapeEditor::startSectionGuide (int section)
{
    guide.start (sectionSteps (section), u8 ("Guía: ") + sectionName (section), sectionColour (section));
}

std::vector<Guide::Step> ApeScapeEditor::sectionSteps (int section)
{
    using Step = Guide::Step;
    const auto ids = [this] (std::vector<juce::String> list) { return unionOf ([this] (const juce::String& id) { return areaOf (id); }, std::move (list)); };
    // Los controles de la etapa elegida: su identificador cambia con la etapa.
    const auto stage = [this] (std::vector<juce::String> names)
    {
        return unionOf ([this] (const juce::String& name) { return areaOf (stageId (proc.selectedStage, name.toRawUTF8())); }, std::move (names));
    };
    const auto each = [this] (std::vector<juce::String> list)
    {
        return [this, list]
        {
            std::vector<R> rects;
            for (const auto& id : list)
                rects.push_back (areaOf (id));
            return rects;
        };
    };

    const int mode = (int) paramValue (proc, "trigger_mode"), interaction = (int) paramValue (proc, "interaction"), ceiling = (int) paramValue (proc, "ceil_mode");
    std::vector<Step> steps;
    const auto add = [&steps] (Step s) { steps.push_back (std::move (s)); };

    switch (section)
    {
        case secHeader:
            add ({ "Presets", u8 ("INIT vuelve a los valores iniciales. De fábrica trae 53 presets por categorías; Tus presets son los que guardas, "
                                  "con los favoritos (★) arriba. Un preset guarda todo el plugin: etapas, formas, disparo, alineación, modos y salida."),
                   ids ({ "preset" }), {}, u8 ("los presets de fábrica parten siempre de INIT, así que no arrastran nada del sonido anterior.") });
            add ({ "Guardar y gestionar", u8 ("Guardar crea un preset con el estado actual. El botón ⋯ renombra, elimina, marca como favorito, importa y exporta "
                                              "presets, abre su carpeta (Documentos\\Blackpanda\\apeSCape\\Presets) y cambia el tamaño de la ventana: un porcentaje, o «Ajustar a la pantalla» para el mayor que quepa."),
                   ids ({ "preset-save", "preset-menu" }) });
            add ({ u8 ("Comparación A/B"), u8 ("A y B son dos versiones completas del plugin. Al pulsar la otra, la actual queda guardada y se carga la otra. "
                                               "A→B copia la que oyes en la otra (la sobrescribe)."), ids ({ "ab-a", "ab-b", "ab-copy" }),
                   u8 ("pulsa B, cambia algo y vuelve a A para comparar.") });
            add ({ "Latencia", u8 ("La latencia que el plugin declara al DAW, que la compensa. Sync y MIDI no añaden ninguna; la añaden el disparo por Audio "
                                   "(su anticipación), Adaptive, el limitador del Ceiling y la Calidad x4 de los clips."), ids ({ "latency" }) });
            add ({ "Medidores", u8 ("KICK: el pico de lo que llega al sidechain. SALIDA: el pico real de la salida (también entre muestras), en amarillo "
                                    "por encima de -6 dB y en rojo si pasa de 0 dBFS. El número es el máximo; pulsa una barra para ponerlo a cero."),
                   ids ({ "meter-kick", "meter-out" }) });
            add ({ "Ayuda", u8 ("Este botón abre el tour, la guía de cada sección y el manual. Con una guía abierta, la cierra."), ids ({ "help" }) });
            break;

        case secDisplay:
            add ({ "Visor", u8 ("La parte grande de la ventana tiene tres vistas. ENVOLVENTE: la forma de la etapa elegida a lo largo de un ciclo (su División); "
                                "arriba el bajo suena entero y abajo queda en silencio. SCOPE: la señal real tras las cuatro etapas. SECCIONES: cuánto sidechain lleva cada parte de la canción. La vista se guarda con el proyecto."),
                   fixedArea (displayArea), {}, {}, each ({ "view-envelope", "view-scope", "view-sections" }) });
            if (proc.sectionsView)
            {
                add ({ u8 ("Cantidad por sección"), u8 ("Una columna por sección: los localizadores de Arrangement y las escenas de Session que tengan nombre. Arrastra arriba o abajo para "
                                                   "dar su cantidad: 100 % es lo que marcan tus etapas y 0 %, nada. Las que se llaman igual comparten cantidad."),
                       ids ({ "sections" }), {}, u8 ("ajusta las etapas a gusto del estribillo y baja la estrofa al 50 %.") });
                add ({ "Encender y restablecer", u8 ("Por sección aplica las cantidades: cambian justo antes de cada sección, sin saltos. Afecta a las cuatro etapas, a Spectra y a RingMod. "
                                                     "Todo al 100 % las devuelve a la normal. Se guardan con el proyecto, no con los presets."),
                       ids ({ "sections-on", "sections-reset" }), {}, u8 ("necesita Ableton Live con MASTER LINK en una pista MIDI. Si cambias el nombre de una sección, conserva su cantidad.") });
            }
            else if (! proc.scopeView)
            {
                add ({ "Editar la forma", u8 ("En la forma Personalizada: clic para añadir un punto, arrastrar para moverlo, clic derecho para borrarlo y "
                                              "arrastrar el rombo de un tramo para curvarlo. En una forma de fábrica, arrastrar a los lados mueve la "
                                              "Posición y el doble clic la convierte en Personalizada."),
                       ids ({ "envelope" }), u8 ("haz doble clic sobre la forma y mueve uno de sus puntos.") });
                add ({ "Herramientas", u8 ("Rejilla: los puntos caen sobre las divisiones del ciclo (Mayús la desactiva un momento). Deshacer y Rehacer "
                                           "recorren las ediciones de esta etapa. Restablecer deja la Personalizada plana, sin ducking."),
                       ids ({ "env-grid", "env-undo", "env-redo", "env-reset" }) });
            }
            else
            {
                add ({ "Scope", u8 ("La salida tras las cuatro etapas (verde) y el kick (gris), con guías a 0, -6, -12 y -24 dBFS. "
                                    "Comprueba aquí que el bajo baja justo cuando entra el kick."), ids ({ "envelope" }) });
                add ({ "Herramientas del Scope", u8 ("El menú elige cuánto tiempo se ve (de una corchea a dos compases, al tempo del proyecto). SUMA dibuja "
                                                     "kick y salida sumados, como se oyen: donde se cancelan, la suma se hunde. + y − cambian el zoom vertical."),
                       ids ({ "scope-span", "scope-sum", "scope-zoom-in", "scope-zoom-out" }) });
            }
            add ({ "Cambiar de vista", u8 ("ENVOLVENTE para dibujar, SCOPE para comprobar el resultado y SECCIONES para repartirlo por la canción. Cambiar de vista nunca cambia el sonido."),
                   ids ({ "view-envelope", "view-scope", "view-sections" }) });
            break;

        case secStages:
            add ({ "Etapas", u8 ("Cuatro etapas de ducking en serie, cada una con su color en el visor. Cada una solo puede quitar más, nunca devolver. "
                                 "Al empezar, la etapa 1 está encendida al 100 % y las otras apagadas."), fixedArea (stagePanel) });
            add ({ "Elegir y encender", u8 ("Pulsa un número para editar esa etapa: los controles de la derecha, la forma del visor y el panel FORMAS pasan a ella. "
                                            "El punto de la esquina (o el clic derecho) la enciende o la apaga sin cambiar de etapa."),
                   ids ({ "stage-1", "stage-2", "stage-3", "stage-4" }) });
            add ({ "Mix", u8 ("La profundidad de la etapa: con 100 % la forma llega hasta el silencio; con 50 %, a la mitad del nivel (-6 dB); con 0 % no hace nada."),
                   stage ({ "mix" }), u8 ("baja el Mix de la etapa 1 hasta que el bajo respire sin desaparecer.") });
            add ({ u8 ("División y Posición"), u8 ("División es la duración del ciclo en figuras del tempo (1/4 = negra; P con puntillo, T tresillo). "
                                                   "Posición mueve el ducking dentro del ciclo, de -1 a +1 ciclo. En MIDI y Audio, División es lo que dura "
                                                   "cada ducking y Posición solo retrasa su comienzo."), stage ({ "rate", "pos" }) });
            add ({ "Curva y Activa", u8 ("Curva acelera o frena la vuelta sin mover los extremos de la forma: a la derecha recupera antes, a la izquierda más tarde. "
                                         "Activa enciende o apaga la etapa, como su punto."), stage ({ "curve", "on" }), {},
                   u8 ("una segunda etapa con 1/16 y poco Mix añade un movimiento fino sobre el bombeo de la primera.") });
            break;

        case secShapes:
        {
            add ({ "Formas", u8 ("La forma de la etapa elegida: arriba el bajo suena entero, abajo queda en silencio. Pulsar una miniatura la asigna a esa etapa "
                                 "(el marco toma su color). Cada etapa tiene su propia forma."), fixedArea (shapePanel) });
            std::vector<juce::String> tiles;
            for (int i = 0; i < ape::factory::count; ++i)
                tiles.push_back ("shape-" + juce::String (i));
            add ({ u8 ("Las de fábrica"), u8 ("Clásica, Ceñida, Suelta y Larga: el bombeo de siempre, con la vuelta cada vez más tarde. Muro y Golpe: huecos de "
                                             "corte seco, largo o corto. Suave: sin aristas. Doble, Corte de cola, Fundido, Oleada y Puerta: formas rítmicas "
                                             "y de efecto. Deja el ratón sobre una para ver qué hace."), ids (tiles) });
            add ({ "Personalizada", u8 ("Tu propia forma, que se dibuja en el visor punto a punto. Cada etapa guarda la suya con el proyecto."),
                   ids ({ "shape-" + juce::String (ape::customShapeIndex) }) });
            add ({ "Editar y biblioteca", u8 ("Editar copia la forma de fábrica en la Personalizada para retocarla. Guardar forma la añade a tu biblioteca "
                                              "(Documentos\\Blackpanda\\apeSCape\\Formas); Mis formas la carga en cualquier etapa y proyecto, y también "
                                              "importa, exporta y elimina."), ids ({ "shape-edit", "shape-save", "shape-library" }) });
            break;
        }

        case secTrigger:
            add ({ "Modo", u8 ("Qué dispara el ducking. Sync sigue el tempo del DAW, sin latencia. MIDI dispara con cada nota que recibe el plugin, sin latencia. "
                               "Audio detecta los golpes del kick en el sidechain y añade un poco de latencia (su anticipación)."),
                   ids ({ "trigger_mode" }) });
            if (mode == 0)
                add ({ "Sync", u8 ("Cada etapa repite su forma según su División, siguiendo el tempo y la posición del DAW, también con el transporte parado. "
                                   "No necesita sidechain: es lo más fiable si el kick sigue la rejilla."), ids ({ "sync-hint" }) });
            else if (mode == 1)
            {
                add ({ "Velocity", u8 ("Cuánto depende la profundidad de la fuerza de la nota: con 0 % todas atenúan igual; con 100 %, una nota a media "
                                       "velocity atenúa la mitad."), ids ({ "midi_vel" }) });
                add ({ "Mantener nota", u8 ("Encendido, el ducking se queda en su punto más bajo mientras la nota esté pulsada y sigue al soltarla: "
                                            "la duración la decide la nota. Apagado, cada nota dispara la forma entera."), ids ({ "midi_hold" }), {},
                       u8 ("envía al plugin una pista MIDI con las notas del kick (cómo se hace depende del DAW).") });
                add ({ "Kick de Live", u8 ("En Ableton Live, dispara con la pista MIDI del bombo sin enviarla a ningún sitio. Conoce cada golpe de antemano: "
                                           "el ducking empieza 3 ms antes, sin latencia."), ids ({ "midi_live", "live-hint" }), {},
                       u8 ("busca MASTER LINK en el navegador de Live, ponlo en una pista MIDI y elige la pista del bombo en BOMBO. Se instala con apeSCape y necesita Max for Live.") });
            }
            else
            {
                add ({ "Algoritmo y Escucha", u8 ("Algoritmo: Clásico para kicks aislados, Complejo para percusión por capas, Denso para redobles rápidos. "
                                                  "Escucha: de dónde salen los golpes, normalmente del sidechain."),
                       ids ({ "det_algo", "det_source" }), {}, u8 ("envía el kick a la entrada de sidechain del plugin y mira que el medidor KICK se mueva.") });
                add ({ u8 ("Qué cuenta como golpe"), u8 ("Sensibilidad: con qué facilidad un golpe cuenta como kick. Umbral: el nivel mínimo. Paso alto y "
                                                         "Paso bajo filtran solo lo que escucha el detector: con el paso bajo a 250 Hz, hats y cajas no disparan."),
                       ids ({ "det_sens", "det_thresh", "det_hpf", "det_lpf" }), {}, {}, each ({ "det_sens", "det_thresh", "det_hpf", "det_lpf" }) });
                add ({ u8 ("Cuándo actúa"), u8 ("Anticipación: mira hacia delante para bajar el bajo antes del golpe (es la latencia). Desplazar adelanta o retrasa "
                                                "cada ducking. Separación evita dobles disparos. Agrupar une ataques cercanos (en Complejo). Dinámica hace que "
                                                "un golpe flojo atenúe menos."),
                       ids ({ "det_look", "det_shift", "det_minint", "det_group", "det_dyn" }) });
            }
            if (mode != 2)
                add ({ "Los otros modos", u8 ("Cambia el Modo para ver sus controles: MIDI muestra Velocity y Mantener nota; Audio, los del detector de golpes. "
                                              "Cada modo guarda sus ajustes aunque no se vean."), ids ({ "trigger_mode" }) });
            break;

        case secAlign:
            add ({ u8 ("Alineación"), u8 ("Si el kick y el bajo comparten graves, pueden sumar o cancelarse según su fase. Esta sección retrasa, gira o invierte "
                                          "el bajo procesado para que sumen. Delay, Fase y Ø actúan siempre; Auto y la luz necesitan el kick en el sidechain."),
                   fixedArea (alignPanel) });
            add ({ "Delay y Fase", u8 ("Delay retrasa el bajo de 0 a 20 ms, con fracciones de muestra y sin añadir latencia al DAW. Fase lo gira con una red de "
                                       "fase: en graves no es un giro exacto (también mueve la fase según la frecuencia), así que úsalo de oído."), ids ({ "align_delay", "align_phase" }) });
            add ({ u8 ("Ø y Auto"), u8 ("Ø invierte la polaridad del bajo. Auto escucha hasta 8 golpes de kick, propone Delay y polaridad, los aplica y "
                                        "lo comprueba con 4 golpes más; si no mejora, lo deshace. Si kick y bajo son el mismo sonido, corrige el retardo "
                                        "exacto; si son distintos, busca la mejor suma en graves con el menor retardo. Sin una relación fiable, lo dice y no toca nada."),
                   ids ({ "align_invert", "align_auto" }), u8 ("pon play y pulsa Auto.") });
            add ({ "Coherencia", u8 ("La luz mide si kick y bajo suman (+1) o se cancelan (-1) por debajo de 200 Hz, solo mientras suena el kick; cerca de 0 "
                                     "no hay relación estable. Debajo, lo que hace o hizo Auto (deja el ratón encima para la explicación completa)."),
                   ids ({ "correlation", "auto-result" }) });
            break;

        case secInteraction:
            add ({ u8 ("Interacción"), u8 ("Tres maneras más de hacer sitio al kick, que se suman a las etapas; solo una a la vez. Las tres necesitan "
                                           "el kick en el sidechain."), ids ({ "interaction" }) });
            if (interaction == 0)
                add ({ "Elige una", u8 ("Adaptive mantiene la fase entre kick y bajo cuando el bajo cambia de nota. Spectra baja el bajo solo en las frecuencias "
                                        "que ocupa el kick. RingMod modula el bajo con el kick, muestra a muestra. Elige una en el menú para ver sus controles."),
                       fixedArea (interactionPanel) });
            else if (interaction == 1)
            {
                add ({ "Adaptive", u8 ("Corrige la fase golpe a golpe: mira cada golpe por adelantado y gira la fase del bajo para que sume con el kick, nota "
                                       "a nota (Auto pone un ajuste fijo). Si la nota del bajo no es la del kick, solo puede alinearlos donde más "
                                       "coinciden. Anticipación (20 a 200 ms) es su latencia; con 100 ms va bien."), ids ({ "adapt_look" }) });
                add ({ "Phase lock", u8 ("Con notas distintas, ningún giro fijo deja kick y bajo en fase todo el golpe. Con Phase lock, mientras suena "
                                         "el kick, el subgrave del bajo (por debajo de 100 Hz) sigue su fase: quedan en fase de verdad. El precio es el tono: "
                                         "durante el golpe ese subgrave suena a la nota del kick, y al acabar vuelve a la suya. Es un interruptor: a medias "
                                         "no mantiene la fase. Necesita 80 ms de anticipación (la sube si hace falta)."), ids ({ "adapt_lock" }), {},
                       u8 ("Escúchalo con el bajo solo: si el cambio de tono molesta, apágalo o deja que el ducking lo tape.") });
                add ({ "Aprender", u8 ("Con el proyecto sonando, graba 4 u 8 compases y calcula para cada golpe el giro que mejor suma kick y bajo en todo "
                                       "el golpe, no solo en la anticipación. Después, en cada golpe que reconoce (misma posición y misma nota) usa lo "
                                       "aprendido; en los demás decide Adaptive como siempre. Se guarda con el proyecto. Rinde con bajos que suenan igual "
                                       "en cada vuelta (audio, samplers, sintes que reinician la fase); con osciladores libres reconoce pocos golpes."),
                       ids ({ "learn", "learn-result" }), {}, u8 ("Pon el bucle del DAW igual o más largo que lo que vas a aprender.") });
            }
            else if (interaction == 2)
            {
                add ({ u8 ("Spectra: cuánto"), u8 ("Cantidad: cuánto se corta. Corte máx.: lo que baja la banda más fuerte del kick con Cantidad al 100 %. "
                                              "Umbral: por debajo de ese nivel el kick no actúa."), ids ({ "spec_amount", "spec_maxcut", "spec_thresh" }), {},
                       u8 ("Cantidad 50 % y Foco hasta 300 Hz para tocar solo los graves.") });
                add ({ u8 ("Spectra: dónde y cómo"), u8 ("Recuperación: lo que tarda cada banda en volver. Foco hasta: por encima de esa frecuencia no se toca nada. "
                                                          "Suavizado: reparte el corte entre bandas vecinas para que suene natural."),
                       ids ({ "spec_release", "spec_focus", "spec_smooth" }) });
            }
            else
            {
                add ({ "RingMod: tipo", u8 ("Amplitud: el bajo baja con cada semiciclo del kick. Anillo: multiplicación real de las dos señales, más agresiva "
                                            "y con frecuencias nuevas."), ids ({ "ring_type" }) });
                add ({ "RingMod: ajuste", u8 ("Cantidad: profundidad. Suave: a 0 % el bajo vuelve en cada semiciclo del kick, a 100 % baja de forma continua con "
                                              "su envolvente. Sensibilidad: cuánto reacciona a un kick flojo."),
                       ids ({ "ring_amount", "ring_smooth", "ring_sens" }) });
            }
            break;

        case secMultiband:
            add ({ "True Multiband", u8 ("Divide el bajo en tres bandas: la etapa 1 actúa sobre los graves, la 2 sobre los medios, la 3 sobre los agudos y la 4 sobre "
                                         "la suma. Sin latencia. Apagado, todas las etapas actúan sobre la señal entera."), ids ({ "mb_on" }), {},
                   u8 ("etapa 1 profunda para el sub y etapas 2 y 3 suaves: el kick tiene su hueco y el bajo conserva el cuerpo.") });
            add ({ "Pendiente", u8 ("Lo abruptos que son los cruces. Más pendiente, menos se pisan las bandas. A 6 dB/oct la suma es exactamente la entrada; "
                                    "en las demás el nivel es plano y la fase gira."), ids ({ "mb_slope" }) });
            add ({ "Cruces y bandas", u8 ("Las dos líneas son los cruces sobre el espectro de la salida (de serie, 100 y 500 Hz): arrástralas para moverlos y "
                                          "haz doble clic para devolverlas. Pulsa el nombre de una banda para escucharla sola, y otra vez para oír todas."),
                   ids ({ "crossover" }) });
            break;

        case secOutput:
            add ({ "Salida", u8 ("Lo que pasa después de las etapas: el ducking sobre Estéreo, Mid o Side, la mezcla con la original, el nivel, "
                                 "la anchura y el Mono Maker, y el Ceiling al final."), fixedArea (outputPanel) });
            add ({ "Ducking sobre", u8 ("Estéreo: todo. Solo Mid: solo el centro, donde suelen estar kick y bajo. Solo Side: solo los lados; "
                                        "el centro queda intacto."), ids ({ "duck_target" }) });
            add ({ "Mezcla y Nivel", u8 ("Mezcla: de 0 % (solo la original, alineada en el tiempo) a 100 % (solo la procesada). Nivel: de -24 a +12 dB, antes del Ceiling."),
                   ids ({ "mix", "out_gain" }) });
            add ({ u8 ("Anchura y Mono Maker"), u8 ("Anchura: 0 % mono, 100 % sin cambios, 200 % lados al doble. Mono Maker pasa a mono lo que hay por debajo de "
                                                    "Mono hasta (20 a 300 Hz) con la pendiente elegida; la suma a mono no cambia."),
                   ids ({ "width", "mono_hz", "mono_on", "mono_slope" }) });
            add ({ "Ceiling", ceiling == 0 ? u8 ("Apagado: no se toca nada. Limitador: mantiene los picos bajo el Techo sin distorsión, con anticipación (latencia). "
                                                 "Clip suave redondea los picos y Clip duro los recorta.")
                                           : u8 ("Techo: el nivel máximo. Con Limitador, Anticipación (su latencia) y Recuperación; con los clips, Suavidad (el suave) "
                                                 "y Calidad x4, que reduce el aliasing a cambio de 32 muestras de latencia."),
                   ids ({ "ceil_mode", "ceil_level", "ceil_look", "ceil_release", "ceil_soft", "ceil_os" }) });
            break;

        default:
            break;
    }
    return steps;
}
