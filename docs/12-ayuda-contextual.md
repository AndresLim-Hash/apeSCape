# Ayuda contextual (tour, guías por sección y tooltips)

Hecho el 2026-11-17 siguiendo el sistema de Reanima (`Reanima/Source/Guide.*`, `TabGuides.*`): mismo aspecto
(oscurecido, contorno que late, bocadillo con «Pruébalo» y «Para empezar», puntos de progreso) y mismas reglas.

## Qué hay

| Pieza | Dónde | Qué hace |
|---|---|---|
| `Guide` | `src/ui/Guide.h` | Capa sobre el lienzo. Cada paso oscurece todo menos su control, lo rodea y lo explica en un bocadillo colocado debajo, encima o a un lado, nunca encima del control. El control iluminado sigue funcionando (`hitTest` deja pasar los clics dentro del contorno). Anterior / Siguiente / Cerrar, flechas, Intro y Esc, «n / total» y un punto por paso. |
| `HelpDot` | `src/ui/Guide.h` | El «?» junto al título de cada panel (y tras ENVOLVENTE/SCOPE en el visor). Abre la guía de su sección; pulsado otra vez, la cierra. |
| Botón «?» de la cabecera | `PluginEditor.cpp` | Menú: tour, guía de cada una de las 9 secciones y el manual PDF instalado (desactivado si no está instalado). Con una guía abierta, la cierra. |
| Contenido | `src/ui/EditorHelp.cpp` | El tour (14 pasos) y las guías de las 9 secciones. Las de Visor, Disparo, Interacción y Salida se construyen según el modo que haya puesto (envolvente, scope o secciones; Sync, MIDI o Audio; Adaptive, Spectra o RingMod; tipo de Ceiling). |
| Tooltips | `PluginEditor.cpp`, `Views.h`, `Look.h` | Todos los controles, revisados con rango y unidades. `Knob` y `ChoiceBox` también lo muestran sobre su nombre, y la caja del valor de cada mando lo copia. Cada forma de fábrica describe lo que hace. |

Cada paso encuentra su control por el identificador del componente (`setComponentID`): el del parámetro para mandos,
listas y botones ligados a parámetros (`det_sens`, `s2_rate`…) y uno propio para lo demás (`preset`, `envelope`,
`meter-kick`…). Así el contorno sigue al control al cambiar de etapa o de modo, y como la guía vive dentro del lienzo
escalado, también a cualquier tamaño de ventana.

## Estado

- `ApeScapeProcessor::tourShown` (atómico) se guarda con el proyecto (`getStateInformation`, propiedad `tourShown`),
  **no** en los presets ni en A/B. Se marca al abrirse el tour.
- Se abre solo si la instancia no lo ha visto y no está marcado «no volver a abrir este tour solo», que es de todo el
  ordenador: `Documentos\Blackpanda\apeSCape\ajustes.xml`, clave `tourNever`.
- Un estado guardado **sin** la propiedad (proyecto anterior a la ayuda) cuenta como visto: no es una instancia nueva.
- La ayuda nunca escribe parámetros ni toca el hilo de audio.

## Comprobado (ApeUiSnapshot, también con AddressSanitizer)

- El tour se abre solo en la primera apertura, ofrece la casilla, marca la instancia y no se repite al reabrir la ventana,
  ni tras guardar y abrir el proyecto, presets, A/B o INIT. Un proyecto sin la propiedad no lo abre.
- Siguiente, Anterior, flecha, Terminar, Esc; repetirlo desde la ayuda empieza desde el principio y sin la casilla.
- Los 14 pasos del tour y 108 guías (9 secciones × 12 combinaciones de disparo, interacción, Ceiling, vista y etapa):
  cada paso encuentra su control visible, el bocadillo cabe en la ventana y no tapa el control.
- El tour al 50, 75, 150 y 200 %: lo mismo, medido también en coordenadas de la ventana escalada.
- Los «?» de las 9 secciones se ven, tienen explicación y no tapan ningún control.
- Todos los controles visibles tienen explicación, también la caja del valor de cada mando, en todos los modos.
- Abrir y recorrer todo no cambia ningún parámetro; con una guía abierta el audio sigue procesándose.

## Sin comprobar

- No lo ha probado nadie a mano dentro de un DAW (foco del teclado para las flechas y Esc en Ableton/Reaper incluido:
  si el DAW se queda el teclado, los botones del bocadillo siguen funcionando).
- Al 50 % el texto del bocadillo se lee pequeño (unos 7 px), igual que el resto de la ventana a ese tamaño.
