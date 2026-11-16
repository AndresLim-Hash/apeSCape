# Fase 7 · Procesamiento avanzado

Estado a 2026-11-16. True Multiband, alineación (Delay, Fase, polaridad, Auto, medidor), Adaptive, Spectra y RingMod.
Lo verificado tiene prueba en `tests/AdvancedTests.cpp` (`build\ApeAdvancedTests.exe`) o medida en
`research/measurements/comparativa_fase7.txt`. Todas las pruebas pasan a 44,1 / 48 / 88,2 / 96 kHz.

## Cadena de señal

```
entrada ─► retardo de anticipación ─► giro de fase · polaridad · Delay
        ─► Spectra | RingMod ─► etapas 1-3 (por banda si True Multiband) ─► etapa 4 ─► salida
sidechain ─► detector · Adaptive · captura para Auto
          └► retrasado igual que la entrada ─► Spectra · RingMod · medidor de correlación
```

Lo que está apagado no se ejecuta: con todo apagado la señal sale idéntica bit a bit y sin latencia.

## Módulos

| Módulo | Archivo | Cómo funciona | Latencia |
|---|---|---|---|
| True Multiband | `multiband/Crossover.h` | 6 dB/oct: primer orden y resta. 12/24/48: Linkwitz-Riley de orden 2, 4 y 8, con pasa-todo de compensación en los graves | 0 |
| Giro de fase | `phase/Hilbert.h` | dos cadenas de 10 pasa-todo de primer orden a 90° entre sí; salida = cos·I + sen·Q | 0 |
| Delay | `phase/Alignment.h` | 0–20 ms, con fundido de 5 ms al cambiarlo; no se declara al DAW | 0 |
| Auto | `phase/Alignment.h` | graba 0,4 s desde el siguiente kick y busca el retardo y la polaridad que más suman kick y bajo bajo 200 Hz | — |
| Medidor | `phase/Alignment.h` | correlación entre kick y bajo bajo 200 Hz, de −1 a +1 | — |
| Adaptive | `adaptive/Adaptive.h` | en cada golpe calcula en forma cerrada el giro de fase que más suma kick y bajo en el tramo siguiente, y lo aplica mientras el bajo está a −20 dB o menos | 100 ms (ajustable 20–200) |
| Spectra | `spectral/Spectra.h` | ecualizador dinámico: 16 campanas a media octava (30 Hz–5,4 kHz) cuya profundidad sigue la energía del kick en cada banda | 0 |
| RingMod | `ringmod/RingMod.h` | Amplitud: ganancia = 1 − k·\|kick\| (como el referente). Anillo: multiplicación real con filtro de continua | 0 |

## Resultados propios

| Prueba | Resultado |
|---|---|
| Cruces: suma de las tres bandas | plana dentro de 0,0001 dB en las cuatro pendientes; a 6 dB/oct es exactamente la entrada (error < 1e-12) |
| Cruces: nivel en el cruce y pendiente | −3,01 dB a 6 dB/oct; −6,02 dB en el resto; pendientes medidas −5,3 / −10,6 / −23,6 / −48,1 dB/oct |
| Red de fase | 90° ± 1,1° de 20 Hz a 16 kHz; módulo plano dentro de 0,0001 dB |
| Giro de fase aplicado | error máximo 0,9°; cambio de nivel < 0,07 dB |
| Delay | 10 ms exactos; cambiarlo en marcha no produce saltos |
| Auto (análisis) | con un bajo adelantado 5 ms e invertido propone 5 ms e invertir |
| True Multiband en el motor | con la etapa 1 abajo, 40 Hz a −32 dB y 4 kHz a 0,000 dB |

Los −32 dB a 40 Hz no son el suelo del ducking: es lo que se cuela en la banda de medios (que la etapa 1 no toca) con un cruce
a 100 Hz y 24 dB/oct. Con 48 dB/oct o un cruce más alto baja más.

## Comparación con el referente

Los dos como VST3 en el mismo host, 48 kHz, bloque de 256, i9-11980HK, 1 instancia, 1 hilo.

| Módulo activo | Latencia referente | Latencia apeSCape | CPU referente | CPU apeSCape |
|---|---|---|---|---|
| Solo etapa 1 | 0 | 0 | 1,58 % | 0,26 % |
| True Multiband 24 dB | 0 | 0 | 2,47 % | 0,44 % |
| Phase 90° | 0 | 0 | 2,09 % | 0,48 % |
| Spectra | 0 | 0 | 3,21 % | 0,92 % |
| RingMod | 128 muestras (2,67 ms) | **0** | 3,05 % | 0,29 % |
| Adaptive | 200 ms | **100 ms** | 2,99 % | 0,59 % |

apeSCape aún no tiene interfaz propia, Mono Maker, Ceiling ni medidores: la CPU subirá. La comparación de CPU no es definitiva.

**Spectra** (kick continuo de 50 Hz, cantidad al 100 %):

| Bajo en | Referente | apeSCape |
|---|---|---|
| 55 Hz | −17,9 dB | −23,7 dB |
| 110 Hz | −5,4 dB | −6,1 dB |
| 220 Hz | −0,7 dB | −1,2 dB |
| 1100 Hz | 0,0 dB | −0,1 dB |
| Tras un kick aislado, de vuelta a −1 dB | a los 1037 ms | a los 400 ms |

El corte máximo de apeSCape es mayor porque está fijado en 24 dB y es ajustable (6–36 dB). La selectividad es parecida.
La recuperación es 2,6 veces más rápida: sigue la caída del propio kick en lugar de un tiempo fijo.

**RingMod** (cantidad 100 %, suave 0 %): los dos llevan la ganancia de 0,02 a ~0,95 en cada semiciclo del kick y no dejan continua.
La energía fuera del tono y de sus bandas laterales es −166 dB en el referente y −137 dB en apeSCape: los dos inaudibles.

**Adaptive** (kick con la cola en 55 Hz y bajo de 55 Hz que entra con una fase distinta en cada negra; energía de kick + bajo
mientras el bajo vuelve, respecto a tenerlo apagado):

| | Latencia | Media | Peor golpe | Mejor golpe |
|---|---|---|---|---|
| Referente | 200 ms | +2,27 dB | +0,03 dB | +5,14 dB |
| apeSCape | 100 ms | +2,00 dB | −0,03 dB | +4,51 dB |

apeSCape consigue algo menos de mejora (0,27 dB) con la mitad de latencia.

## Anticipación de Adaptive: lo que se ha medido

El objetivo era comprobar si hace falta menos de 200 ms. Resultado con dos casos:

| Anticipación | Misma nota, fase cambiante | Kick de barrido y bajo que cambia de nota (frecuencias distintas) |
|---|---|---|
| 50 ms | +1,99 dB | **−0,33 dB** (10 correcciones, alguna de −1,1 dB) |
| 100 ms | +2,00 dB | −0,02 dB (5 correcciones) |
| 200 ms | +2,00 dB | 0,00 dB (ninguna corrección) |

Conclusión: cuando kick y bajo comparten frecuencia, 50 ms bastan. Cuando no la comparten, su fase relativa gira sola y no hay
alineación estable; un tramo de 50 ms es demasiado corto para darse cuenta y hace correcciones que perjudican. Con 100 ms el
efecto es neutro. Por eso el valor por defecto es **100 ms**, y 50 ms queda como opción para quien priorice la latencia.

## Decisiones de comportamiento

- Con Adaptive encendido y sin corrección en vigor, el bajo pasa intacto: se parte exactamente del ajuste manual.
- Adaptive solo corrige si la fase relativa se mantiene en el tramo (coherencia ≥ 0,7) y la mejora prevista supera un margen.
- En Sync con latencia (Adaptive), el reloj se consulta en el instante del audio que está saliendo, para que el ducking no se adelante.
- Delay, Fase y polaridad siguen activos con Spectra y RingMod (en el referente quedan en suspenso).
- Fase a 0° desconecta la red de fase: sin giro no hay ninguna alteración.

## Limitaciones y pendientes

1. **Auto** está probado como análisis, pero el recorrido completo en el plugin (pulsar, capturar, escribir Delay y polaridad)
   no se ha probado en un DAW. Solo ajusta Delay y polaridad, no Fase. No se ha comparado con el Auto del referente.
2. **Multibanda de fase lineal**: no está. Solo existe el modo de latencia cero (el mismo comportamiento que el referente).
3. **Spectra de alta resolución** (por FFT, con latencia): no está. Solo existe el modo de latencia cero, con resolución de media octava.
4. **Adaptive con 50 ms** puede corregir mal cuando kick y bajo no comparten frecuencia (tabla de arriba).
5. Mover un cruce durante la reproducción se suaviza por bloque; no se ha medido si deja algún artefacto.
6. Todo está probado con señales sintéticas y en mono dentro de las pruebas del núcleo; el estéreo solo se ha ejercitado a
   través del host de medida. Falta la escucha con material real.
7. El medidor de correlación y el resultado de Auto no se ven en ninguna parte hasta que haya interfaz.
8. Sin probar en un DAW, con 8 y 16 instancias, ni en macOS.
