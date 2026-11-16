# Presets de fábrica y validador de Steinberg

Estado a 2026-11-16.

## Presets de fábrica

53 presets propios, en `src/plugin/FactoryPresets.h`. Van dentro del plugin (no dependen de archivos instalados) y aparecen en
la lista de presets bajo «De fábrica», con un submenú por categoría. Los del usuario siguen debajo, en «Tus presets».
Cada preset parte de los valores por defecto y cambia solo lo que indica.

**Sobre el referente.** Sus presets de fábrica van dentro de su binario: no hay archivos en disco y su manual no los lista.
Sacarlos de ahí sería ingeniería inversa, que este proyecto no hace, y copiar sus valores tampoco sería trabajo propio. Por
eso el banco es original: cubre los usos de un sidechain multietapa, pero **no se ha comprobado que coincida con la lista del
referente**, ni en nombres ni en número. Si se quiere la misma organización, basta una captura de su menú de presets.

| Categoría | Presets |
|---|---|
| Bombeo (Sync, sin latencia) | Negras clásico · Negras ceñido · Negras suelto · House largo · Pop discreto · Solo el golpe · Muro de trance · Corcheas · Tresillos de negra · A contratiempo · Tresillo latino (3 + 3 + 2) |
| Multietapa | Golpe y cola · Respira cada compás · Tres contra cuatro · Semicorcheas vivas · Ola de compás · Negras con fantasma · Movimiento completo |
| Kick real (Audio; necesita el kick en el sidechain) | Sigue al kick · Sigue al kick, ceñido · Kick y bajo en fase (Adaptive) · Solo donde suena el kick (Spectra) · Redobles y kicks rápidos · Kick con capas encima · Más fuerte, más hondo · Sin latencia · RingMod suave · RingMod de anillo |
| MIDI | Una nota, un bombeo · Abajo mientras dure la nota · Según la fuerza de la nota · Notas cortas, golpe corto |
| Multibanda | Solo los graves · Graves a fondo, medios suaves · Hueco para el sub · Brillo que respira · Medios al ritmo, graves quietos · Kick real por bandas · Corte limpio a 48 dB |
| Estéreo y salida | Graves en mono · Bombeo solo en el centro · Bombeo solo en los lados · En paralelo al 50 % · Con limitador de seguridad · Con clip suave |
| Creativos | Puerta en corcheas · Trance gate en semicorcheas · Tartamudeo en tresillos · Doble golpe · Oleada de compás · Se apaga cada dos compases · Escalera de cuatro pasos · Diente de sierra |

Tres usan una forma dibujada punto a punto (Tresillo latino, Escalera de cuatro pasos y Diente de sierra).

### Comprobado (batería de compatibilidad)

- Los 53 tienen nombres distintos.
- Todos los parámetros que piden existen y sus valores caben en el rango; el resto queda por defecto.
- Todos suenan con un bajo, un kick en el sidechain y una nota por negra: salida finita, sin picos fuera de lugar y ninguno mudo.
- Guardar y cargar el proyecto con cada uno da el mismo sonido, muestra a muestra, y conserva el nombre.

### Sin comprobar

- **No se han escuchado.** Los valores están elegidos con criterio, pero ninguno se ha afinado de oído con material real.
- El submenú por categorías no se ha visto dentro de un DAW.
- No se exponen como programas del DAW (la lista propia de Reaper o Cubase): cambiar de programa desde el DAW podría pisar los
  ajustes del proyecto al abrirlo, y se ha preferido no arriesgarlo.

## Validador de Steinberg

Validador oficial del VST3 SDK 3.8.1 (build 84), compilado desde el código de Steinberg con `tools\validar_vst3.bat`, en modo
extendido (`-e`). Informe completo en `research/measurements/vst3_validator.txt`.

| Pasada | Resultado |
|---|---|
| Primera | 536 pruebas superadas, **1 fallida**: «Programlist 000 → Program 000: has no name» |
| Tras corregir | **537 superadas, 0 fallidas** |

El fallo: el único programa que el plugin declara al DAW no tenía nombre. Ahora se llama «apeSCape».

El validador cubre, entre otras cosas: buses y disposiciones de altavoces, activación y desactivación, cambios de frecuencia
(22,05 a 1,5 MHz) y de tamaño de bloque, precisión de 32 bits, automatización de los 73 parámetros muestra a muestra,
silencio, guardado y carga del estado, hilos y creación y destrucción repetidas. Anota que el procesado en 64 bits no está
admitido: es correcto, el plugin trabaja en 32 bits de cara al DAW.

Siguen **sin ejecutar** pluginval y clap-validator (binarios descargados; el CLAP no tiene todavía validación externa).
