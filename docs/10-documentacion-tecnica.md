# Documentación técnica

apeSCape 0.9.0. Para quien vaya a mantener o ampliar el código.

## Arquitectura

| Capa | Carpeta | Depende de |
|---|---|---|
| Motor DSP | `src/dsp` (solo cabeceras, C++20, espacio de nombres `ape`) | biblioteca estándar; **ningún framework** |
| Plugin | `src/plugin` | JUCE 9.0.4 (parámetros, buses, estado, presets) |
| Interfaz | `src/ui` | JUCE |
| CLAP | — | `clap-juce-extensions` envuelve el mismo procesador (JUCE 9.0.4 no trae CLAP) |

El motor se puede compilar y probar solo (`ApeDspTests`, `ApeAdvancedTests`, `ApeOutputTests`). Si algún día se cambia de
framework, es lo que se conserva.

## Recorrido de la señal (`ape::Engine::process`, muestra a muestra)

1. **Disparo.** Sync: fase del reloj (`SyncClock`) anclada a la posición del DAW. MIDI: notas. Audio: `TransientDetector`
   sobre el sidechain. Los disparos de MIDI y Audio esperan en una cola lo mismo que se retrasa el audio.
2. **Ganancia de cada etapa** (`StageEngine`): tabla de 4096 puntos de la forma (`ShapeTable`), Curva (`warpPhase`), Mix y un
   suavizado de 1 ms.
3. **Retardo de anticipación** del audio (modo Audio + Adaptive) y, si hace falta, **giro de fase** con una red de Hilbert
   (`HilbertNetwork`, dos cadenas de 10 pasatodos).
4. **Adaptive**: calcula en forma cerrada el giro que más suma kick y bajo en el tramo siguiente y lo aplica mientras el bajo
   está por debajo de −20 dB.
5. Polaridad y **Delay** de alineación (`FadingDelay`, con fundido al cambiar).
6. **Spectra** (16 campanas TPT a media octava) o **RingMod**.
7. **Multibanda** (`ThreeBandSplitter`, Linkwitz-Riley con compensación pasatodo) y ganancias: etapa 1 graves, 2 medios,
   3 agudos, 4 todo. Sin multibanda, las cuatro se multiplican.
8. **Destino** del ducking (estéreo, Mid o Side), **mezcla** con la señal seca alineada y nivel de salida.
9. **Estéreo** (Mono Maker y anchura) y **Ceiling** (limitador con anticipación, o clip con sobremuestreo x4 y ADAA).
10. Protección final: una muestra no finita sale como cero y se cuenta (`nonFiniteCount`, debe ser siempre 0).

Latencia declarada = anticipación del modo Audio + anticipación de Adaptive + latencia del Ceiling
(`Engine::latencySamples`, función pura de los parámetros y la frecuencia).

## Hilos

| Hilo | Qué hace | Regla |
|---|---|---|
| Audio | `processBlock`, `processBlockBypassed` | no reserva memoria, no bloquea, no avisa al DAW |
| Mensajes | interfaz, estado, presets, temporizador del procesador (15 Hz) | declara la latencia, ejecuta el análisis de Auto |

Comunicación entre ambos, siempre sin esperas: parámetros atómicos del `AudioProcessorValueTreeState`; formas personalizadas
por `TableMailbox` (el audio la recoge si puede, nunca espera); medidores y scope por atómicos (`ScopeData`: 1024 columnas
de picos sobre 8 negras, indexadas por posición musical, más las últimas 16384 muestras para el espectro); captura para Auto
por `AlignCapture`.

## Parámetros (72, identificadores estables)

El orden en el DAW es el de esta tabla. **No cambiar identificadores ni añadir parámetros en medio**: rompería la
automatización de proyectos guardados. Los nuevos, al final, con otro `versionHint`.

| Identificador | Nombre | Rango | Inicio |
|---|---|---|---|
| `s{n}_on` (n = 1..4) | Etapa n Activa | sí / no | solo la 1 |
| `s{n}_mix` | Etapa n Mix | 0 a 100 % | 100 la 1, 0 las demás |
| `s{n}_rate` | Etapa n División | 15 valores, de 2/1 a 1/32 | 1/4 |
| `s{n}_pos` | Etapa n Posición | −1 a 1 ciclos | 0 |
| `s{n}_shape` | Etapa n Forma | 12 de fábrica + Personalizada | Clásica |
| `s{n}_curve` | Etapa n Curva | −100 a 100 % | 0 |
| `trigger_mode` | Disparo | Sync, MIDI, Audio | Sync |
| `midi_vel` | MIDI Velocity a profundidad | 0 a 100 % | 0 |
| `midi_hold` | MIDI Mantener nota | sí / no | no |
| `det_algo` | Detector Algoritmo | Clásico, Complejo, Denso | Clásico |
| `det_source` | Detector Fuente | Sidechain, Entrada principal | Sidechain |
| `det_sens` | Detector Sensibilidad | 0 a 100 % | 50 |
| `det_thresh` | Detector Umbral | −80 a 0 dB | −40 |
| `det_hpf` / `det_lpf` | Detector Paso alto / bajo | 10 a 2000 Hz / 100 a 20000 Hz | 30 / 250 |
| `det_minint` | Detector Separación mínima | 2 a 250 ms | 30 |
| `det_group` | Detector Agrupar ataques | 0 a 80 ms | 25 |
| `det_shift` | Detector Desplazar | −4 a 4 ms | 0 |
| `det_look` | Detector Anticipación | 0 a 8 ms | 5 |
| `det_dyn` | Detector Profundidad según golpe | 0 a 100 % | 0 |
| `align_delay` | Alineación Delay | 0 a 20 ms | 0 |
| `align_phase` | Alineación Fase | 0 a 360° | 0 |
| `align_invert` | Alineación Invertir polaridad | sí / no | no |
| `align_auto` | Alineación Auto (pulsación) | sí / no | no; nunca se guarda encendido |
| `interaction` | Interacción | Apagada, Adaptive, Spectra, RingMod | Apagada |
| `adapt_look` | Adaptive Anticipación | 20 a 200 ms | 100 |
| `spec_amount`, `spec_maxcut`, `spec_release`, `spec_thresh`, `spec_focus`, `spec_smooth` | Spectra | 0–100 %, 6–36 dB, 10–1000 ms, −80 a −20 dB, 60–20000 Hz, 0–100 % | 50, 24, 120, −50, 20000, 30 |
| `ring_type`, `ring_amount`, `ring_smooth`, `ring_sens` | RingMod | Amplitud / Anillo, 0–100 % | Amplitud, 50, 0, 50 |
| `mb_on` | True Multiband | sí / no | no |
| `mb_low` / `mb_high` | Multibanda Cruce 1 / 2 | 25–12700 Hz / 31,5–16000 Hz | 100 / 500 |
| `mb_slope` | Multibanda Pendiente | 6, 12, 24, 48 dB/oct | 24 |
| `mb_solo` | Multibanda Escuchar banda | Todas, Graves, Medios, Agudos | Todas |
| `duck_target` | Ducking sobre | Estéreo, Solo Mid, Solo Side | Estéreo |
| `mix` | Mezcla Dry/Wet | 0 a 100 % | 100 |
| `out_gain` | Nivel de salida | −24 a 12 dB | 0 |
| `mono_on`, `mono_hz`, `mono_slope` | Mono Maker | sí / no, 20–300 Hz, 6 / 12 / 24 dB/oct | no, 120, 6 |
| `width` | Anchura estéreo | 0 a 200 % | 100 |
| `ceil_mode` | Ceiling | Apagado, Limitador, Clip suave, Clip duro | Apagado |
| `ceil_level`, `ceil_soft`, `ceil_look`, `ceil_release`, `ceil_os` | Ceiling | −12–0 dB, 0–100 %, 0–5 ms, 10–500 ms, sí / no | 0, 50, 3, 80, no |

## Estado y presets

- **Proyecto** (`getStateInformation`): el árbol XML del `AudioProcessorValueTreeState` en binario de JUCE, con propiedades
  añadidas: `stateVersion` (1), `customShape1..4` (`"x,y,curva;…"`), `presetName`, `uiWidth`, `selectedStage`, `scopeView`.
  Datos corruptos o ajenos se ignoran.
- **Preset de usuario**: el mismo XML en texto, `Documentos/Blackpanda/apeSCape/Presets/*.apepreset`.
- **Forma de usuario**: una línea `"x,y,curva;…"`, `.../Formas/*.apeforma`.
- **Presets de fábrica**: tabla en `src/plugin/FactoryPresets.h`; cada uno indica solo lo que cambia respecto al inicio.
  Para añadir uno basta una línea; la batería de compatibilidad comprueba que sus valores caben en rango y que suena.
- Identificadores del plugin: fabricante `Bpnd`, código `Apsc`, CLAP `com.blackpanda.apescape`.

## Compilar y publicar (Windows)

| Orden | Resultado |
|---|---|
| `build.bat` | todo, en `build\`; el instalador en `dist\apeSCape-Setup-<versión>.exe` |
| `build.bat <objetivo> nopause` | un solo objetivo |
| `build_asan.bat` | pruebas con AddressSanitizer, en `build_asan\` |
| `tools\validar_vst3.bat` | validador de Steinberg (necesita el SDK en `tools\validadores\vst3sdk`) |

Para publicar una versión: cambiar `VERSION` en `CMakeLists.txt` y el número en `docs/manual/manual.html`, regenerar el PDF
(Edge: `msedge --headless=new --no-pdf-header-footer --print-to-pdf=docs\manual\Manual-apeSCape.pdf docs\manual\manual.html`),
`build.bat`, pasar las pruebas y el validador.

El instalador (`tools/installer`) es propio, sin herramientas externas: un `.exe` con el VST3, el CLAP y el manual como
recursos. Instala en la subcarpeta `Blackpanda` de `Common Files\VST3` y de `Common Files\CLAP`, que comparten todos los
plugins de la marca, y retira las copias sueltas de versiones anteriores. Opciones: `/silencioso`, `/desinstalar` y `/carpeta <ruta>` (instala bajo una carpeta, sin permisos ni registro;
es como se prueba). **No está firmado**: Windows muestra el aviso de SmartScreen.

## Pruebas

| Ejecutable | Qué cubre |
|---|---|
| `ApeDspTests`, `ApeAdvancedTests`, `ApeOutputTests` | el motor, sin framework, a 44,1 / 48 / 88,2 / 96 kHz |
| `ApeHostTests` | el plugin real ante lo que hace un DAW (126 comprobaciones, incluidos los 53 presets) |
| `ApeUiSnapshot <carpeta>` | la ventana: ayudas, editor con ratón simulado, estado, presets, A/B; guarda capturas |
| `ApeBench` | CPU por configuración, instancias y ventana |
| `tools/reaper/host_check.lua` | VST3 y CLAP dentro de Reaper, con render |
| `RefProbe` | host de medida para cualquier VST3 (el nuestro o el referente) |

Diagnóstico en un DAW: con la variable de entorno `APESCAPE_TRACE` definida antes de abrirlo, el plugin escribe su actividad
en `%TEMP%\apescape_trace.txt`.

## Pendiente para macOS

El `CMakeLists.txt` ya pide binario universal (arm64 + x86_64, macOS 11) y AU además de VST3 y CLAP, y el motor no usa nada
propio de Windows. Sin compilar ni probar: faltan el instalador `.pkg`, la firma o las instrucciones para abrirlo sin firma, y
`threadCpuSeconds` del banco de rendimiento.
