# apeSCape Â· BlackPanda

Procesador de sidechain multietapa: cuatro etapas de ducking en serie, multibanda y alineaciÃ³n de fase entre kick y bajo.

**Estado: motor DSP completo (Fase 8).** Cuatro etapas con 12 formas, disparo Sync, MIDI y Audio, True Multiband,
alineaciÃ³n de fase, Adaptive, Spectra, RingMod, Mono Maker, anchura, mezcla y Ceiling. **Sin interfaz propia todavÃ­a**:
el DAW muestra la lista de 72 parÃ¡metros. Ver `docs/03-fase6-motor.md`, `docs/04-fase7-avanzado.md` y `docs/05-fase8-salida.md`.

Pruebas: `build\ApeDspTests.exe`, `build\ApeAdvancedTests.exe` y `build\ApeOutputTests.exe`.

## Compilar (Windows)

Requisitos: Visual Studio Build Tools 2026 con C++ (incluye CMake y Ninja). Tras clonar: `git submodule update --init --recursive`.

- Doble clic en `build.bat`, o `build.bat <objetivo> nopause` desde una consola.
- Resultado: `build\apeSCape_artefacts\Release\VST3\apeSCape.vst3` y `...\CLAP\apeSCape.clap`.
- Pruebas del nÃºcleo: `build\ApeDspTests.exe`.

## Estructura

| Carpeta | Contenido |
|---|---|
| `src/dsp` | motor, en C++ puro sin framework |
| `src/plugin` | envoltorio JUCE (parÃ¡metros, buses, estado) |
| `tests` | pruebas del nÃºcleo |
| `tools/refprobe` | host de medida: carga cualquier `.vst3` y registra parÃ¡metros, latencia, CPU y respuesta a seÃ±ales de prueba |
| `docs` | investigaciÃ³n del referente y decisiones tÃ©cnicas |
| `research/measurements` | datos medidos |
| `external` | JUCE 9.0.4 y clap-juce-extensions (submÃ³dulos) |
