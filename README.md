# apeSCape · Blackpanda

Procesador de sidechain multietapa: cuatro etapas de ducking en serie, multibanda y alineación de fase entre kick y bajo.

**Versión 0.11.0 (beta): las doce fases están hechas en Windows; falta la escucha con material real y macOS.**
Instalador en `dist\apeSCape-Setup-0.11.0.exe` (lo genera `build.bat`), manual en `docs/manual/Manual-apeSCape.pdf`,
documentación técnica en `docs/10-documentacion-tecnica.md` y cierre en `docs/11-fase12-producto-final.md`.

Motor DSP completo, interfaz propia y compatibilidad comprobada en Reaper. Cuatro etapas con 12 formas,
disparo Sync, MIDI y Audio, True Multiband, alineación de fase, Adaptive, Spectra, RingMod, Mono Maker, anchura, mezcla y
Ceiling, con 53 presets de fábrica (`docs/09-presets-fabrica.md`). Ayuda dentro del plugin: tour de bienvenida, guía por
sección (el «?» de cada panel) y explicación emergente en todos los controles (`docs/12-ayuda-contextual.md`).
Detección de fase y Auto (Alineación) rehechos y medidos: `docs/13-auto-align.md`. VST3 y CLAP probados en Reaper y el VST3 pasa el validador
de Steinberg (537 de 537); en Ableton Live 12 se han
probado Adaptive (Phase lock y Aprender) y las secciones (`docs/15-cantidad-por-seccion.md`); **sin probar en otros DAW**.
En Ableton Live, «Kick de Live» (modo MIDI) dispara con la pista de bombo que cuenta MASTER LINK: `src/link` y
`tools/installer/master_link` son copias de la carpeta `MasterLink` (los cambios se hacen allí). Decisiones en `docs/14-kick-de-live.md`.
Ver `docs/03-fase6-motor.md`, `docs/04-fase7-avanzado.md`, `docs/05-fase8-salida.md`, `docs/06-fase9-interfaz.md` y
`docs/07-fase10-compatibilidad.md`. Rendimiento medido en `docs/08-fase11-optimizacion.md` (0,35 % de un núcleo por defecto,
2,7 % con todo activado; `build\ApeBench_artefacts\Release\ApeBench.exe` lo repite).

Pruebas: `build\ApeDspTests.exe`, `build\ApeAdvancedTests.exe`, `build\ApeOutputTests.exe`,
`build\ApeHostTests_artefacts\Release\ApeHostTests.exe` (compatibilidad con DAW) y
`build\ApeUiSnapshot_artefacts\Release\ApeUiSnapshot.exe <carpeta>` (interfaz y estado; además guarda capturas).
`build\ApeAlignTests_artefacts\Release\ApeAlignTests.exe` (detección de fase y Auto con el plugin real; `real` prueba con loops
de la biblioteca de Splice del usuario si están en este ordenador).
`build_asan.bat` repite las pruebas con AddressSanitizer.

## Compilar (Windows)

Requisitos: Visual Studio Build Tools 2026 con C++ (incluye CMake y Ninja). Tras clonar: `git submodule update --init --recursive`.

- Doble clic en `build.bat`, o `build.bat <objetivo> nopause` desde una consola.
- Resultado: `build\apeSCape_artefacts\Release\VST3\apeSCape.vst3` y `...\CLAP\apeSCape.clap`.

## Estructura

| Carpeta | Contenido |
|---|---|
| `src/dsp` | motor, en C++ puro sin framework |
| `src/plugin` | envoltorio JUCE (parámetros, buses, estado, presets, datos del scope) |
| `src/ui` | interfaz |
| `src/link` | receptor de MASTER LINK (copia) |
| `tests` | pruebas del núcleo, de la salida y de la interfaz |
| `tools/refprobe` | host de medida: carga cualquier `.vst3` y registra parámetros, latencia, CPU y respuesta a señales de prueba |
| `tools/reaper` | comprobación automática en Reaper |
| `docs` | investigación del referente, decisiones técnicas, una nota por fase y capturas |
| `research/measurements` | datos medidos |
| `external` | JUCE 9.0.4 y clap-juce-extensions (submódulos) |
