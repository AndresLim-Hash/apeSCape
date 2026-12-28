# Cantidad de sidechain por sección (MASTER LINK)

Fecha: 2026-12-28 · versión 0.11.0

La vista SECCIONES del visor da a cada parte de la canción su cantidad de sidechain, sin dibujar automatización.

- **Qué escala:** el Mix de las cuatro etapas y la Cantidad de Spectra y de RingMod. Fase, nivel, mezcla y Ceiling no cambian. 100 % es lo que marcan las etapas; no se puede pasar de ahí.
- **De dónde sale la sección:** si suena una escena de Session, manda la escena (`/ml/scene`); si no, los localizadores (`/ml/sections`) con la posición del host. Antes del primer localizador, 100 %.
- **El cambio:** dura como mucho 20 ms y termina 3 ms antes de la sección (`SectionDepth.h`), así que el primer kick ya lleva la cantidad nueva. Cuenta con la latencia del plugin y con el bucle del DAW.
- **Escena lanzada:** `/ml/next` da el pulso en que entra y el cambio cae en su sitio. Con un MASTER LINK anterior al 28-12-2026 no hay ese aviso y el cambio llega cuando Live lo cuenta, algo tarde.
- **Nombres:** una sección es su nombre, sin distinguir mayúsculas; las que se llaman igual comparten cantidad, sean localizadores o escenas. Sin nombre, cuenta su sitio en la lista.
- **Al cambiar el nombre** conserva la cantidad. Si quedan otras con el nombre de antes, se copia; si el nombre nuevo ya existía, toma la de ese. Solo se sigue el cambio con el plugin cargado y MASTER LINK en marcha.
- **Se guarda** con el proyecto, no con los presets ni con A/B (como lo aprendido de Adaptive). Los proyectos de antes la abren apagada.
- **Sin MASTER LINK**, la cantidad normal. Si la señal se pierde con la canción sonando o exportando, siguen las últimas secciones hasta parar. Al abrir un proyecto valen los localizadores guardados con él hasta que llega la primera señal (15 s como mucho con la canción parada).
- **Límites:** 256 localizadores. No es un parámetro: el DAW no la automatiza.
- **Pruebas:** `ApeHostTests.exe secciones` y las capturas `8_secciones*` de `ApeUiSnapshot`, con un MASTER LINK simulado.

## Prueba en Ableton Live 12.4.5 (28-12-2026)

VST3 a 48 kHz y 120 BPM, con el MASTER LINK del 28-12 a las 11:19. Un tono continuo de 1 kHz por apeSCape (Sync, 1/4, 100 %): lo que baja el tono en cada pulso es la cantidad de sidechain. Un solo apeSCape en el proyecto.

| Prueba | Ajustado | Medido |
|---|---|---|
| Exportación, cuatro localizadores | 100 / 50 / 100 / 26 % | igual; cambia en el pulso de cada localizador |
| Arrangement grabado en tiempo real, desde el segundo localizador | 50 / 100 / 26 % | igual |
| Escenas lanzadas en Session | 100 / 50 / 0 % | igual, cambia en el compás |
| Exportación tras guardar, cerrar y reabrir | la misma | idéntica a la primera, muestra a muestra |

- Sin clics: el mayor salto entre muestras es el del propio tono (0,0653).
- **Fallo encontrado y corregido:** con la canción parada, la vista marcaba la sección del reloj libre del dibujo y no la del cursor. El audio usaba la posición correcta. El transporte simulado de las pruebas avanzaba parado y lo ocultaba; hay una prueba nueva.
- **Sin probar en Live:** el bucle, cambiar nombres con la canción sonando, la versión CLAP y varios apeSCape a la vez.
