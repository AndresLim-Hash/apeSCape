# Fase 12 · Producto final

Estado a 2026-11-16. Versión **0.9.0 (beta)**, Windows.

Se llama 0.9.0 y no 1.0 a propósito: todo lo comprobable con pruebas está comprobado, pero el plugin **no se ha escuchado con
material real ni se ha abierto en Ableton**, y eso es lo que falta para darlo por terminado.

## Entregables

| Entregable | Dónde | Estado |
|---|---|---|
| Instalador de Windows | `dist\apeSCape-Setup-0.9.0.exe` (13,5 MB; no va al repositorio, lo genera `build.bat`) | hecho; probado en carpeta de pruebas |
| Manual de usuario | `docs/manual/Manual-apeSCape.pdf` (11 páginas) y `manual.html` | hecho |
| Documentación técnica | `docs/10-documentacion-tecnica.md` | hecha |
| Presets de fábrica | 53, dentro del plugin (`docs/09-presets-fabrica.md`) | hechos; sin escuchar |
| Biblioteca de envolventes | 12 formas de fábrica + biblioteca del usuario (`.apeforma`) | hecha |
| Informe de rendimiento y latencia | `docs/08-fase11-optimizacion.md` | hecho |
| Informe de compatibilidad | `docs/07-fase10-compatibilidad.md` y `docs/09-presets-fabrica.md` (validador) | hecho |
| Instalador de macOS | — | **no hecho** (aplazado por decisión del usuario) |

## El instalador

Propio, en C++, sin herramientas externas (`tools/installer`). Un solo `.exe` con el VST3, el CLAP y el manual dentro.

- Pregunta, pide permiso de administrador y copia a `Common Files\VST3\Blackpanda`, `Common Files\CLAP\Blackpanda` y
  `Archivos de programa\Blackpanda\apeSCape` (manual y desinstalador). **Todos los plugins de la marca van en esa subcarpeta
  `Blackpanda`** (también BeatShuffler y Reanima); las copias sueltas de versiones anteriores se retiran al instalar.
- Se registra en «Aplicaciones y características» de Windows.
- Escribe cada archivo primero aparte y lo cambia al final: si el DAW tiene el plugin abierto, falla con un mensaje claro y
  deja intacto lo que había.
- Desinstalar quita todo menos los presets del usuario.
- Opciones: `/silencioso`, `/desinstalar`, `/carpeta <ruta>`.

### Comprobado (con `/carpeta`, sin tocar el sistema)

| Prueba | Resultado |
|---|---|
| Instalar | los cuatro archivos quedan idénticos, byte a byte, a los compilados |
| El VST3 instalado carga en un host | sí (versión 0.9.0, 73 parámetros) |
| Instalar encima de una instalación anterior | correcto |
| Instalar con el plugin en uso | falla con código 2, el original queda intacto y no deja restos |
| Desinstalar con el desinstalador copiado | no queda ningún archivo; el desinstalador se borra solo en unos segundos |

### Sin comprobar

- **La instalación real en el sistema**: la petición de permiso, las carpetas de `Archivos de programa`, la entrada en
  «Aplicaciones y características» y la desinstalación desde ahí. Ese camino no se ha ejecutado.
- Las ventanas de mensajes (todas las pruebas han sido en modo silencioso).
- **No está firmado**: Windows mostrará el aviso de SmartScreen. Sin certificado no tiene arreglo.
- Un antivirus podría desconfiar de un instalador sin firma que se copia a sí mismo; no se ha probado con ninguno.

## Estado del plugin al cerrar las doce fases

| Área | Comprobado | Sin comprobar |
|---|---|---|
| Motor | tres baterías a 44,1 / 48 / 88,2 / 96 kHz; medidas frente al referente | escucha con material real |
| Compatibilidad | 126 pruebas propias, AddressSanitizer, validador de Steinberg 537 / 537, Reaper (VST3 y CLAP) | Ableton, FL Studio, Studio One; pluginval y clap-validator |
| Interfaz | ayudas, editor, estado, presets, A/B; capturas a 100 % y 150 % | dentro de un DAW: menús, diálogos, redimensionado; 4K al 300 % en pantalla real |
| Rendimiento | 0,35 % / 2,7 % de un núcleo; ventana 2–4 % | AMD, Apple Silicon |
| Presets | cargan, suenan, se guardan | afinado de oído; parecido con los del referente |
| Instalador | carpeta de pruebas | instalación real con permisos |
| macOS | el proyecto está preparado (universal, AU) | todo: no se ha compilado |

## Limitaciones conocidas del plugin

1. CLAP en Reaper: primer render desalineado si la latencia cambia con el audio cerrado (`docs/07`). Dos renders mudos sin explicar.
2. Detector: un golpe sobre la cola del anterior puede detectarse hasta 4,6 ms tarde.
3. Adaptive con menos de 100 ms puede corregir mal si kick y bajo no comparten frecuencias.
4. Clips x4: aliasing residual de −45 dB (duro) y −65 dB (suave) a 48 kHz, peor que el referente (−53 y −80 dB).
5. Sin multibanda de fase lineal, sin Spectra de alta resolución, limitador sin pico real, A/B sin compensar el volumen.
6. Pro Tools no es compatible (haría falta AAX).

## Siguiente paso recomendado

1. Instalar y escuchar en Ableton, comparando con el referente mientras dure su periodo de prueba (hasta el 22 de noviembre
   de 2026 aproximadamente).
2. Con lo que salga de la escucha: afinar valores de inicio y presets, y decidir si hace falta mejorar el aliasing de los clips.
3. Después, macOS.
