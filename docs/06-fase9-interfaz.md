# Fase 9 · Interfaz

Estado a 2026-11-16. Primera versión completa de la ventana. Capturas en `docs/capturas/`, generadas sin DAW por
`build\ApeUiSnapshot_artefacts\Release\ApeUiSnapshot.exe <carpeta>`, que además ejecuta las comprobaciones de abajo.

## Qué hay

| Zona | Contenido |
|---|---|
| Cabecera | marca, lista de presets, Guardar, menú (renombrar, eliminar, favorito, importar, exportar, tamaño), A / B / A→B, latencia declarada, medidores de kick y salida |
| Panel grande | **Envolvente**: forma de la etapa elegida sobre el kick y la salida del último ciclo, con las demás etapas activas de fondo. **Scope**: salida y kick con guías a 0 / −6 / −12 / −24 dBFS, SUMA, tramo de 1/8 a 2/1 y zoom vertical |
| Etapas | cuatro botones (elegir y encender), Mix, División, Posición, Curva |
| Formas | 12 de fábrica y Personalizada; Editar, Guardar forma, Mis formas |
| Disparo | modo; en Audio, los once controles del detector; en MIDI, Velocity y Mantener nota |
| Alineación | Delay, Fase, Ø, Auto, indicador de coherencia y resultado del último Auto |
| Interacción | Adaptive, Spectra o RingMod, cada uno con sus controles |
| True Multiband | activar, pendiente, y los dos cruces arrastrables sobre el espectro de la salida, con escucha por banda |
| Salida | destino del ducking, Mezcla, Nivel, Anchura, Mono Maker, Ceiling con sus controles |

Editor de envolventes (forma Personalizada): clic añade un punto, arrastrar lo mueve, clic derecho lo borra, el rombo de cada
tramo lo curva, rejilla con ajuste (Mayús lo desactiva), Deshacer / Rehacer / Restablecer por etapa. Doble clic o «Editar» sobre
una forma de fábrica la copia a Personalizada. En una forma de fábrica, arrastrar a los lados cambia la Posición.

Presets: carpeta `Documentos/Blackpanda/apeSCape/Presets` (todo el plugin) y `.../Formas` (una curva), compartidas por todos los
proyectos y formatos.

## Cómo está hecha

- Todo se dibuja en un lienzo fijo de 1200 × 780 que se escala entero: la ventana se redimensiona con proporción fija
  (de 600 × 390 a 3600 × 2340) y nada se deforma, tampoco con el escalado de pantalla del sistema. El tamaño se guarda en el proyecto.
- **Barras negras a los lados (corregido el 2026-12-28).** En una pantalla 4K al 300 % (1280 × 720 puntos) la ventana de
  1200 × 780 no cabe: Ableton recortaba el alto y dejaba el ancho, el editor se encogía dentro para guardar la proporción y se
  veía el fondo negro del envoltorio VST3 de JUCE. En CLAP el lienzo escalaba solo por el ancho y se habría cortado por abajo.
  Ahora la ventana se abre a un tamaño que cabe en la pantalla (`widthThatFits`), el editor ocupa siempre todo el hueco que da
  el host y el lienzo va entero y centrado en él, con el fondo del plugin alrededor. `ApeUiSnapshot` lo comprueba con seis huecos.
- El audio nunca espera a la interfaz: escribe picos por columna (indexados por posición musical, para que la imagen quede quieta)
  y las últimas muestras de la salida en memoria fija; la interfaz las lee 30 veces por segundo.
- El espectro se calcula en el hilo de la interfaz (FFT de 8192 puntos).
- Cada control tiene su explicación en español al pasar el ratón.

## Comprobado

| Prueba | Resultado |
|---|---|
| Todos los controles visibles tienen explicación | sí |
| Escalado al 150 % | proporción intacta; captura `5_midi_ringmod_150.png` |
| Editor: añadir, mover y borrar un punto, deshacer, rehacer, restablecer | correcto (ratón simulado) |
| Doble clic convierte una forma de fábrica en personalizada | correcto |
| Guardar y cargar el proyecto | conserva todos los parámetros, las formas personalizadas y la etapa elegida |
| Preset global: guardar y cargar como texto | idéntico |
| A/B | cada lado recuerda sus ajustes |
| CPU del plugin con la interfaz cerrada, etapa 1, 48 kHz / 256 | 0,39 % (0,26 % antes de alimentar el scope) |

## Sin hacer o sin probar

1. **No se ha abierto en ningún DAW.** Todo lo anterior es con la ventana creada fuera de un host. Falta comprobar el
   redimensionado, los menús, los diálogos de archivo y el teclado dentro de Ableton, Reaper y los demás.
2. **No hay presets de fábrica** todavía (son parte de la Fase 12).
3. **A/B sin compensación de volumen**: cambia de estado, pero no iguala el nivel.
4. Deshacer / Rehacer solo cubre las formas, no los mandos (para eso está el deshacer del DAW).
5. Los menús, los diálogos de nombre y los de archivo están escritos pero no se han ejercitado de forma automática.
6. No se ha medido el coste de CPU del dibujo con la ventana abierta.
7. El diseño es una primera propuesta: colores, tamaños y reparto de paneles están por validar a ojo en tus monitores.
8. Sin probar en macOS.
