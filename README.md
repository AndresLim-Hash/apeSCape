# apeSCape · BlackPanda

Procesador de sidechain multietapa: cuatro etapas de ducking en serie, multibanda y alineación de fase entre kick y bajo.

**Estado: motor DSP completo e interfaz propia (Fase 9).** Cuatro etapas con 12 formas, disparo Sync, MIDI y Audio,
True Multiband, alineación de fase, Adaptive, Spectra, RingMod, Mono Maker, anchura, mezcla y Ceiling. La interfaz es una primera
versión y **todavía no se ha probado dentro de un DAW**. Ver `docs/03-fase6-motor.md`, `docs/04-fase7-avanzado.md`,
`docs/05-fase8-salida.md` y `docs/06-fase9-interfaz.md`.

Pruebas: `build\ApeDspTests.exe`, `build\ApeAdvancedTests.exe`, `build\ApeOutputTests.exe` y
`build\ApeUiSnapshot_artefacts\Release\ApeUiSnapshot.exe <carpeta>` (interfaz y estado; además guarda capturas).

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
| `tests` | pruebas del núcleo, de la salida y de la interfaz |
| `tools/refprobe` | host de medida: carga cualquier `.vst3` y registra parámetros, latencia, CPU y respuesta a señales de prueba |
| `tools/reaper` | comprobación automática en Reaper |
| `docs` | investigación del referente, decisiones técnicas, una nota por fase y capturas |
| `research/measurements` | datos medidos |
| `external` | JUCE 9.0.4 y clap-juce-extensions (submódulos) |
