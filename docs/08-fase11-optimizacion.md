# Fase 11 · Optimización

Estado a 2026-11-16. Medido en el equipo de pruebas (i9-11980HK, Windows 10), compilación Release, con
`build\ApeBench_artefacts\Release\ApeBench.exe` (`tests/Bench.cpp`). Datos completos en
`research/measurements/bench_antes.txt` y `bench_despues.txt`.

Todas las cifras son **porcentaje de un núcleo en tiempo real**. «Peor bloque» es el percentil 99,9 del tiempo de un bloque:
lo que importa para no dar chasquidos.

## Resultado

- **El audio ya era barato y no se ha tocado**: 0,35 % con el ajuste por defecto y 2,65 % con todo activado a la vez.
- **La ventana era lo caro y se ha optimizado**: de 6,5–18 % a 1,8–3,9 % de un núcleo, sin cambiar lo que se ve.

## Audio: coste por configuración (48 kHz, bloque de 256)

| Configuración | Media | Peor bloque | A 96 kHz |
|---|---|---|---|
| Sync, 1 etapa (por defecto) | 0,36 % | 0,41 % | 0,72 % |
| Sync, 4 etapas | 0,36 % | 0,48 % | 0,72 % |
| MIDI | 0,25 % | 0,29 % | 0,48 % |
| Audio, detector Clásico | 0,35 % | 0,40 % | 0,71 % |
| Audio, detector Complejo | 0,38 % | 0,51 % | 0,74 % |
| Fase manual + Delay | 0,59 % | 0,73 % | 1,15 % |
| Audio + Adaptive | 0,67 % | 1,39 % | 1,36 % |
| Spectra | 0,96 % | 1,18 % | 1,99 % |
| RingMod | 0,39 % | 0,44 % | 0,77 % |
| Multibanda 24 dB/oct | 0,55 % | 0,70 % | 1,06 % |
| Multibanda 48 dB/oct | 0,68 % | 0,86 % | 1,40 % |
| Mono Maker + anchura | 0,39 % | 0,53 % | 0,76 % |
| Limitador | 0,52 % | 0,65 % | 1,01 % |
| Clip suave sin sobremuestreo | 0,42 % | 0,45 % | 0,83 % |
| Clip suave x4 | 1,26 % | 1,45 % | 2,45 % |
| **Todo a la vez** (Audio, Spectra, multibanda 48 dB, 4 etapas, fase, Mono Maker, clip x4) | **2,70 %** | **3,04 %** | **5,43 %** |

- El coste **no depende del tamaño de bloque**: con todo activado, de 2,7 % a 2,8 % entre 16 y 2048 muestras, y el peor bloque
  nunca pasa del 3,9 %.
- El pico de Adaptive (1,39 %) es el cálculo del giro de fase, una vez por golpe: unos 50 µs.
- Con la ventana abierta el medidor de pico real añade 0,34 % (0,69 % en total con el ajuste por defecto).

## Instancias (48 kHz / 256, cada una en su hilo)

| Ajuste | 1 | 8 | 16 |
|---|---|---|---|
| Por defecto: suma | 0,36 % | 3,8 % | 10,9 % |
| Por defecto: la más lenta | 0,36 % | 0,56 % | 0,72 % |
| Todo a la vez: suma | 2,7 % | 29,9 % | 91,5 % |
| Todo a la vez: la más lenta | 2,7 % | 4,1 % | 5,9 % |

Con 16 hilos a la vez cada instancia cuesta el doble que sola: los 8 núcleos físicos se reparten con hyper-threading y baja el
turbo. No es un efecto del plugin (las instancias no comparten nada; lo comprueba la batería de compatibilidad). Aun en el peor
caso, 16 instancias con todo activado caben en un solo núcleo.

## Ventana abierta (hilo de la interfaz, audio sonando)

| Vista | Antes | Después |
|---|---|---|
| Envolvente, 1200 × 780 | 13,0 % | 3,4 % |
| Scope, 1200 × 780 | 6,5 % | 1,8 % |
| Envolvente, 2400 × 1560 (4K) | 18,0 % | 3,9 % |
| Scope, 2400 × 1560 (4K) | 13,2 % | 2,3 % |

Qué se ha cambiado:

1. La envolvente y el scope se guardan dibujados y solo se rehacen cuando cambia algo de lo que muestran: un parámetro, una
   forma, la etapa elegida, el tamaño, o el tramo de audio de fondo (una vez por ciclo y otra al terminar de llegar la salida).
2. El cursor de reproducción es una línea aparte que se mueve sin redibujar lo de debajo.
3. Las 13 miniaturas de formas y los 4 botones de etapa ya no se repintan 30 veces por segundo, solo al cambiar un parámetro.
4. Los medidores se repintan solo si cambia lo que se ve (pasos de 0,25 dB).
5. El espectro del multibanda se refresca 15 veces por segundo en vez de 30.

Las capturas de `ApeUiSnapshot` salen iguales que antes y sus comprobaciones pasan.

## Decisiones

- **Sin SIMD en el motor.** El coste lo dominan filtros recursivos que dependen de su propia salida anterior y no se
  vectorizan bien; el único bucle largo (el sobremuestreo) ya usa cuatro acumuladores. Con 2,7 % en el peor caso, reescribir
  el motor pondría en riesgo la exactitud muestra a muestra a cambio de casi nada. La prioridad del proyecto pone la calidad y
  el tiempo por delante de la CPU.
- **Aliasing de los clips: se queda en x4** (−45 dB clip duro, −65 dB clip suave a 48 kHz; el referente mide −53 y −80 dB).
  Mejorarlo exige x8, que duplica el coste del módulo y cambia su latencia. Queda como opción si en la escucha se nota.

## Latencia (sin cambios en esta fase)

| Modo | apeSCape | Referente (medido) |
|---|---|---|
| Sync, MIDI, Spectra, RingMod, multibanda, Mono Maker | 0 | 0 (RingMod: 128 muestras) |
| Audio | 5 ms (ajustable de 0 a 8) | 8 ms |
| Adaptive | +100 ms (ajustable de 20 a 200) | 200 ms |
| Limitador | +3 ms (ajustable de 0 a 5) | 7,67 ms |
| Clips con sobremuestreo x4 | +32 muestras | — |

La declarada coincide con la real muestra a muestra en todos los casos (batería de compatibilidad).

## Sin hacer o sin probar

1. Medido en un solo equipo. Sin AMD, sin Apple Silicon.
2. El coste de la ventana se ha medido con el dibujo por software de la prueba, no dentro de un DAW.
3. No se ha comparado la CPU con el referente en igualdad de condiciones (su versión de prueba incluye protección).
4. Nada de esto sustituye a la escucha con material real, que sigue pendiente.
