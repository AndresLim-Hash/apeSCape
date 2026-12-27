# Kick de Live (MASTER LINK)

Fecha: 2026-12-28 · versión 0.10.0

En modo MIDI, el botón «Kick de Live» toma los golpes de la pista de bombo que cuenta MASTER LINK (Max for Live), en vez de las notas que lleguen al plugin.

- **Por qué en el modo MIDI y no como cuarto modo:** `trigger_mode` tiene tres valores; un cuarto movería lo ya automatizado y guardado. `midi_live` es un parámetro nuevo, al final y apagado: los proyectos de antes suenan igual.
- **Cuándo dispara:** MASTER LINK da el dibujo entero (pulso y fuerza de cada golpe), así que se busca `leadMs` (3 ms) por delante de la posición de la canción. Suena igual que esas notas por MIDI puestas 3 ms antes, con cualquier tamaño de bloque y sin latencia (`ApeHostTests.exe live`).
- **Mantener nota** no actúa con él: MASTER LINK no manda la duración.
- **Sin MASTER LINK** (3 s sin señal) vuelve a disparar con las notas que reciba, y lo dice.
- **Límites:** solo clips MIDI y con la canción sonando. En un bucle de la canción, un golpe justo en su primer pulso no lleva los 3 ms de adelanto. Si el dibujo se está cambiando en ese instante, se sigue en el bloque siguiente.
- **Copias:** `src/link` es `MasterLink/receptor` y `tools/installer/master_link` es `MasterLink/instalador`. Los cambios se hacen allí.
- **Pruebas:** usan los puertos 47900 y siguientes (`MASTERLINK_FIRST_PORT`), para no hablar con un Live abierto.
