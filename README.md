# apeSCape · BlackPanda

Procesador de sidechain multietapa: cuatro etapas de ducking en serie, multibanda y alineación de fase entre kick y bajo.

**Estado: motor básico (Fase 6).** Cuatro etapas con 12 formas y disparo Sync, MIDI y Audio. Sin interfaz propia todavía
(muestra la lista de parámetros del DAW) y sin multibanda, fase, Spectra, RingMod, Mono Maker ni Ceiling. Ver `docs/03-fase6-motor.md`.

## Compilar (Windows)

Requisitos: Visual Studio Build Tools 2026 con C++ (incluye CMake y Ninja). Tras clonar: `git submodule update --init --recursive`.

- Doble clic en `build.bat`, o `build.bat <objetivo> nopause` desde una consola.
- Resultado: `build\apeSCape_artefacts\Release\VST3\apeSCape.vst3` y `...\CLAP\apeSCape.clap`.
- Pruebas del núcleo: `build\ApeDspTests.exe`.

## Estructura

| Carpeta | Contenido |
|---|---|
| `src/dsp` | motor, en C++ puro sin framework |
| `src/plugin` | envoltorio JUCE (parámetros, buses, estado) |
| `tests` | pruebas del núcleo |
| `tools/refprobe` | host de medida: carga cualquier `.vst3` y registra parámetros, latencia, CPU y respuesta a señales de prueba |
| `docs` | investigación del referente y decisiones técnicas |
| `research/measurements` | datos medidos |
| `external` | JUCE 9.0.4 y clap-juce-extensions (submódulos) |
