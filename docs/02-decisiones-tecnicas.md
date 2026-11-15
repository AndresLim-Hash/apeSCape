# Fases 3–5 · Decisiones técnicas, arquitectura y prototipo

Estado a 2026-11-15. Lo marcado como **verificado** se ha compilado y medido en este repositorio; lo demás es diseño.

## 1. Framework: JUCE 9 frente a iPlug2

| Criterio | JUCE 9.0.4 | iPlug2 |
|---|---|---|
| VST3 | propio. **Verificado**: compila y lo carga nuestro host | propio (no probado aquí) |
| AU v2 | propio (lo usan ya Reanima y BeatShuffler en macOS) | propio (no probado aquí) |
| CLAP | **no lo trae** (comprobado en el código de la 9.0.4). Se añade con `clap-juce-extensions`, proyecto de la comunidad cuyo README solo declara JUCE 6–8. **Verificado**: compila con JUCE 9.0.4 y Reaper 7.86 lo carga con sidechain, parámetros y cambio de latencia en marcha. **Sin verificar**: otros hosts CLAP (FL Studio, Bitwig, Studio One) y `clap-validator` | propio |
| Sidechain, MIDI, automatización, PDC | **verificado** en el prototipo (bus de sidechain, entrada MIDI, latencia declarada = medida) | disponible (no probado aquí) |
| Gráficos | motor propio; en Windows, Direct2D por GPU; ya tenemos un estilo «tipo Serum» hecho en dos plugins | IGraphics (NanoVG o Skia): habría que rehacer el estilo |
| Licencia | Starter **gratis** hasta 20 000 USD/año de ingresos; Indie 40 USD/mes; Pro 175 USD/mes; o AGPLv3. JUCE 9 mantiene precios y EULA de JUCE 8 | libre y gratuito, sin límite |
| Coste de adopción | nulo: mismo compilador, CMake y scripts que los otros plugins | alto: framework, gráficos y empaquetado nuevos |

**Decisión: JUCE 9.0.4 + CMake**, con el DSP en una biblioteca sin JUCE.

Motivos: para uso privado es gratuito; da el mejor resultado a igualdad de DSP porque el sonido no depende del framework, sino del
motor, que es nuestro; y reutiliza herramientas, estilo visual y experiencia de Reanima y BeatShuffler. El único punto débil es CLAP.

Lo que no se ha hecho: **no se ha construido un prototipo en iPlug2**. La fila de iPlug2 procede de su documentación pública, no de
pruebas propias. Si el adaptador CLAP diera problemas en hosts reales, el plan B es escribir el envoltorio CLAP directamente
sobre el motor (que no depende de JUCE), no cambiar de framework.

Precios: [JUCE 9: sin cambios de precio ni de EULA](https://forum.juce.com/t/juce-9-no-pricing-or-eula-changes/69000) ·
[límites por nivel](https://forum.juce.com/t/revenue-limits-for-juce-tiers/61058). Conviene confirmar las cifras en juce.com si el producto llegara a venderse.

## 2. Arquitectura

```
DAW ──► src/plugin   (JUCE: buses, parámetros, estado, MIDI, transporte, editor)
            │  ape::EngineParams + ape::TransportInfo por bloque
            ▼
        src/dsp      (C++20 puro, sin JUCE, sin reservas de memoria en process)
```

Cadena de señal prevista (el orden de Mono Maker y Ceiling es el documentado en el referente; el resto es decisión nuestra):

```
entrada ─► alineación (Delay · Phase · Ø) ─► modo exclusivo (Adaptive | Spectra | RingMod)
        ─► [True Multiband: etapa 1 graves · etapa 2 medios · etapa 3 agudos] ─► etapa 4 (suma)
        ─► Mono Maker / anchura ─► Ceiling ─► salida
sidechain ─► detector de transitorios ─► disparos ─► envolventes de las 4 etapas
          └► análisis de fase, Spectra y RingMod
```

Módulos (una carpeta por módulo en `src/dsp`, cada uno con sus pruebas en `tests/`):

| Carpeta | Contenido | Estado |
|---|---|---|
| `core` | etapa, suavizado de ganancia, línea de retardo | prototipo |
| `envelope` | forma por puntos, tabla para el audio, curvas de fábrica | prototipo |
| `sync` | reloj musical anclado al DAW | prototipo |
| `trigger`, `midi`, `detector` | disparo MIDI y detector de transitorios | Fase 6 |
| `multiband`, `phase`, `adaptive`, `spectral`, `ringmod` | procesamiento avanzado | Fase 7 |
| `stereo`, `ceiling`, `metering` | salida | Fase 8 |
| `src/plugin`, `src/ui`, `src/presets` | parámetros, interfaz, presets | Fases 6–9 |

Reglas del hilo de audio: sin reservas de memoria, sin bloqueos, sin disco. Las formas se editan en el hilo de la interfaz y el audio
solo lee una tabla ya calculada; el intercambio de tabla será sin bloqueo (dos copias y un índice atómico, con fundido entre ambas).
El Scope recibe el audio por una cola de un productor y un consumidor.

Decisiones de DSP ya tomadas:

- **Envolvente**: segmento exponencial monótono (`curveSegment`): con curvatura 0 es una recta y nunca sobrepasa los puntos. Una
  spline cúbica o de Hermite sobrepasa en esquinas bruscas, y en una curva de ganancia un sobrepaso es un error audible.
- **Aplicación**: ganancia calculada muestra a muestra a partir de la fase del ciclo (no por bloque), con un limitador de
  velocidad de cambio (de 1 a 0 en 1 ms). Sin latencia.
- **Fase y tiempo en doble precisión**; audio en precisión simple. Los filtros de cruce de graves usarán doble precisión en su estado.
- **Identificadores de parámetro estables** (`s1_mix`, `s1_rate`…) con número de versión, para no romper proyectos guardados.

Lo que las medidas del referente cambian en nuestro diseño (ver `01-investigacion-referente.md`, sección 8):

- **Multibanda**: la suma plana con fase pasa-todo es el suelo a igualar. El modo de fase lineal y el de 6 dB con reconstrucción
  perfecta son donde podemos ser mejores.
- **Adaptive**: el referente corrige con giro de fase, no con retardo. Un giro de fase por evento se puede aplicar con una red de
  Hilbert sin latencia; la anticipación solo hace falta para *decidir* la corrección antes del golpe. Eso hace plausible reducir los
  200 ms a algo cercano a lo que dura el ducking, pero hay que demostrarlo.
- **Spectra**: su recuperación (casi 1 s) es más larga que una negra a 120 BPM, así que el bajo no llega a recuperarse. Un tiempo de
  recuperación ajustable es una mejora con utilidad clara. Su profundidad independiente del nivel hay que decidir si la imitamos.
- **RingMod**: es modulación de amplitud por |kick|. Ofreceremos ese comportamiento y además la multiplicación real, como opciones.
- **Mono Maker**: paso alto de 6 dB/oct sobre el canal lateral. Pendientes más altas (12 y 24 dB/oct) dan un plegado más completo
  por debajo del corte; se ofrecerán si la suma mono sigue siendo exacta.
- **Ceiling**: el limitador del referente es limpio (0,00 % THD en régimen estable, ningún sobrepico). Es el listón.

## 3. Sistema de latencia

Cada módulo declara su latencia algorítmica; el motor las suma según lo que esté activo y el plugin la comunica al DAW.

| Módulo | Referente (medido) | Objetivo de apeSCape |
|---|---|---|
| Sync, MIDI | 0 | 0 |
| Audio | 8 ms | anticipación ajustable de 0 a 8 ms |
| Multibanda | 0 (IIR) | 0 en modo mínima latencia; declarada en modo fase lineal |
| Spectra | 0 | 0 en modo temporal; declarada en modo de alta resolución |
| RingMod | 128 muestras | la mínima que exija el suavizado; objetivo ≤ 128 |
| Adaptive | 200 ms | menor que 200 ms si se demuestra fiable; si no, 200 ms |
| Ceiling | ≈ 7,7 ms | 0 en clip sin sobremuestreo; anticipación corta en limitador |

Son objetivos, no resultados. Se distinguen cinco conceptos y cada uno se mide por separado en `tests/`: latencia algorítmica,
de procesamiento (CPU), declarada al DAW, compensada por PDC y retardos musicales (Align Delay, Shift, Position), que no se declaran.

Cambio de latencia en reproducción: el referente documenta que como AU y en el CLAP de FL Studio reserva siempre la latencia
máxima. Adoptamos la misma idea con un ajuste **Latencia: Dinámica / Reservada**; qué DAW necesita cuál se decidirá con pruebas reales.

**Verificado en el prototipo**: con la anticipación de 8 ms activada, la latencia declarada (353 / 384 / 706 / 768 muestras a
44,1 / 48 / 88,2 / 96 kHz) coincide a la muestra con el retardo medido; desactivada, 0.

## 4. Optimización

- Línea base x86-64 con SSE2 (lo que garantiza el compilador en 64 bits); rutas AVX2/FMA con detección en ejecución solo en los
  módulos donde una medida demuestre mejora (FFT de Spectra, FIR del multibanda de fase lineal).
- AVX-512 descartado aunque el i9-11980HK lo tenga: baja la frecuencia del procesador y los AMD equivalentes no lo comparten.
- Apple Silicon: binario universal; NEON a través de las mismas rutinas vectoriales y Accelerate/vDSP para la FFT.
- Cálculo compartido: una sola fase de reloj y un solo detector para las cuatro etapas; módulos apagados no se ejecutan.
- Denormales: `ScopedNoDenormals` en el bloque; NaN e infinitos se cortan a la salida del motor.
- Sin sobremuestreo por defecto: solo en Ceiling (clip) y RingMod si la medida de aliasing lo justifica.

## 5. Prototipo de Fase 5 (verificado)

| Prueba | Resultado |
|---|---|
| Compilación Windows x64, MSVC 14.51, JUCE 9.0.4 | VST3 y CLAP generados |
| Pruebas del núcleo (`ApeDspTests`) a 44,1 / 48 / 88,2 / 96 kHz | todas pasan: sin discontinuidades, idéntico con bloques de 32 a 1024 y 37 muestras, mix 0 % bit a bit, latencia exacta |
| Carga por la interfaz VST3 (`RefProbe`) | buses entrada + sidechain + salida, MIDI, 17 parámetros + bypass |
| CPU, 1 instancia, 1 hilo, i9-11980HK | 0,21 % de tiempo real a 48 kHz/256; 1,05 % a 96 kHz/32 |

Comprobación en Reaper 7.86 (portable en `C:\Users\<usuario>\REAPER`, ASIO a 44,1 kHz), con `tools/reaper/check_plugins.lua`:

| Plugin | Carga | Pines | PDC que ve el DAW al activar un modo con 8 ms |
|---|---|---|---|
| apeSCape CLAP | sí | 4 entradas (principal + sidechain), 2 salidas | 353 muestras |
| apeSCape VST3 | sí | 4 entradas, 2 salidas | 353 muestras |
| Referente VST3 (modo Audio) | sí | 4 entradas, 2 salidas | 353 muestras |

El cambio de latencia se hizo con el motor de audio en marcha y Reaper lo recogió en los tres casos. No se ha comprobado todavía
que el audio quede alineado tras el cambio (hace falta un render con una pista de referencia).

La cifra de CPU **no es comparable** con la del referente (1,93 % y 4,36 % en las mismas condiciones): el prototipo solo tiene
cuatro etapas Sync y un retardo. Sirve como suelo de coste del envoltorio.

Sin verificar todavía: `clap-validator`, el validador VST3 de Steinberg, Ableton Live y los demás DAW, macOS, y 8 y 16 instancias.

## 6. Decisiones pendientes

1. CLAP: validado en Reaper. Falta pasarlo por `clap-validator` y por otros hosts; si fallara, envoltorio CLAP propio.
2. Reaper instalado en modo portable para pruebas automatizables (licencia de evaluación de 60 días; para seguir usándolo hay que comprarla). Sus rutas de plugins están limitadas a apeSCape y al referente: la carpeta VST3 del sistema tiene 719 plugins y el escaneo completo tarda más de diez minutos.
3. Arquitectura del multibanda de fase lineal (FIR directo frente a IIR con inversión temporal por bloques) tras medir latencia y pre-eco.
4. Algoritmo de Spectra sin latencia: banco de filtros frente a EQ dinámico; se decide con medidas de artefactos.
5. Anticipación real que necesita Adaptive.
6. Suavizado de ganancia: limitador de velocidad actual frente a un suavizado con derivada continua, por escucha A/B.
7. Formato de los archivos de preset y de forma (propuesta: JSON legible, con número de versión).
8. Nombres y dibujo de las 12 formas de fábrica.
9. Instaladores sin firma: en Windows aparecerá el aviso de SmartScreen; en macOS habrá que quitar la cuarentena a mano o firmar ad hoc. Para uso privado es aceptable.
