# Fase 8 · Procesamiento final

Estado a 2026-11-16. Mono Maker, anchura, destino Mid/Side del ducking, mezcla, nivel de salida, Ceiling y medidores.
Lo verificado tiene prueba en `tests/OutputTests.cpp` (`build\ApeOutputTests.exe`) o medida en
`research/measurements/comparativa_fase8.txt`. Las tres baterías de pruebas pasan a 44,1 / 48 / 88,2 / 96 kHz.

## Orden de la salida

```
etapas ─► destino del ducking (Estéreo · solo Mid · solo Side) ─► mezcla Dry/Wet ─► nivel de salida
       ─► Mono Maker y anchura ─► Ceiling ─► medidores ─► salida
```

Con todo en su valor neutro la señal no pasa por ninguna operación: sale idéntica bit a bit.

## Módulos

| Módulo | Archivo | Cómo funciona | Latencia |
|---|---|---|---|
| Mono Maker | `stereo/Stereo.h` | paso alto sobre el canal Side (20–300 Hz; 6, 12 o 24 dB/oct). El Mid no se toca | 0 |
| Anchura | `stereo/Stereo.h` | escala el Side, de 0 % (mono) a 200 % | 0 |
| Ducking sobre | `Engine.h` | el ducking se aplica a todo, solo al Mid o solo al Side; la otra parte se toma sin atenuar | 0 |
| Mezcla | `Engine.h` | la señal original se retrasa lo mismo que la procesada, así que nunca hay filtro de peine | 0 |
| Limitador | `ceiling/Ceiling.h` | anticipación de 0 a 5 ms (3 por defecto): mínimo deslizante de la ganancia necesaria, recuperación exponencial y media móvil que convierte el escalón en rampa | = anticipación |
| Clip suave / duro | `ceiling/Ceiling.h` | curva recta hasta la rodilla y tangente hiperbólica hasta el techo; o recorte directo | 0, o 32 muestras con x4 |
| Sobremuestreo x4 | `ceiling/Ceiling.h` | FIR de fase lineal + antialiasing por antiderivada en la curva | 32 muestras exactas |
| Medidores | `Engine.h` | pico de kick y de salida, pico real entre muestras (x4, bajo demanda), reducción del Ceiling, correlación | — |

## Resultados propios

| Prueba | Resultado |
|---|---|
| Mono Maker: suma a mono (L + R) | idéntica a la entrada (±0,00000 dB) con las tres pendientes |
| Mono Maker: Side en el corte / a 30 Hz (corte en 120 Hz) | 6 dB/oct: −3,0 / −12,3 dB · 12 dB/oct: −3,0 / −24,1 dB · 24 dB/oct: −6,0 / −48,2 dB |
| Mono Maker: Side a 2 kHz | −0,015 dB (6 dB/oct); 0,000 dB (12 y 24) |
| Anchura | 0 % deja los dos canales iguales; 200 % duplica el Side |
| Ducking solo Mid / solo Side | la parte no elegida pasa intacta |
| Mezcla con latencia (Adaptive, 100 ms) | original y procesada salen alineadas: un solo impulso |
| Clips sin sobremuestreo | nunca superan el techo; por debajo del techo (o de la rodilla), intactos bit a bit; latencia 0 |
| Clip suave | curva continua, creciente y de pendiente nunca mayor que 1 |
| Sobremuestreo | retardo medido 32 muestras = latencia declarada; respuesta plana dentro de 0,015 dB hasta 15 kHz |
| Limitador | ningún pico por encima del techo con tono, ráfaga y ruido con picos, con 0, 1 y 5 ms; por debajo del techo, intacto |
| Pico real | un tono a fs/4 con muestras a 0,707 se lee como 0,98 |

## Comparación con el referente (48 kHz)

| Modo | Plugin | Latencia | Pico con +6 dB | THD | Aliasing (5 kHz a +6 dB) | CPU |
|---|---|---|---|---|---|---|
| Limitador | referente | 7,67 ms | 1,0000 | 0,00 % | −155 dB | 2,02 % |
| Limitador | apeSCape | **3,00 ms** | 1,0000 | 0,00 % | −155 dB | 0,48 % |
| Clip suave | referente | 7,67 ms | 0,9994 | 21,6 % | −80 dB | 3,00 % |
| Clip suave | apeSCape, sin latencia | 0 | 0,9993 | 21,6 % | **−27 dB** | 0,49 % |
| Clip suave | apeSCape, x4 | 0,67 ms | 0,9327 | 23,3 % | −65 dB | 1,92 % |
| Clip duro | referente | 7,67 ms | 1,0000 | 23,3 % | −53 dB | 2,54 % |
| Clip duro | apeSCape, sin latencia | 0 | 1,0000 | 23,6 % | **−25 dB** | 0,38 % |
| Clip duro | apeSCape, x4 | 0,67 ms | 0,9338 | 24,9 % | −45 dB | 1,17 % |

Limitador, tras una ráfaga a +6 dB: los dos recuperan −3 dB en 44–45 ms, −1 dB en 123–124 ms y −0,1 dB en 303–304 ms
(con la recuperación de apeSCape en su valor por defecto, 80 ms), y ninguno deja pasar un pico.

Mono Maker a 6 dB/oct: igual que el referente (Side a −3,0 dB en el corte y −12,3 dB a 30 Hz; L + R intacto).
Las pendientes de 12 y 24 dB/oct son propias.

CPU: i9-11980HK, 1 instancia, 1 hilo, bloque de 256.

## Lo que hay que saber de los clips

- **Sin sobremuestreo el aliasing es alto** (−25 a −27 dB con un tono de 5 kHz a +6 dB, un caso extremo). Es el precio de la
  latencia cero. El referente no ofrece esa opción: siempre añade 7,67 ms.
- **Con x4** el clip suave queda en −65 dB (el referente, −80 dB) y el duro en −45 dB (el referente, −53 dB), con 0,67 ms de latencia
  en vez de 7,67. A 88,2 y 96 kHz el clip duro con x4 baja a −62 y −86 dB.
- **Con x4 la salida se queda 0,6 dB por debajo del techo.** Una señal limitada en banda rebasa siempre el nivel al que se
  recortó; para cumplir el techo sin volver a recortar (lo que devolvería el aliasing) se recorta 0,6 dB más abajo.
- El limitador trabaja sobre picos de muestra, no sobre picos reales entre muestras. El medidor de pico real sí los ve.

## Limitaciones y pendientes

1. En aliasing de los clips con x4, apeSCape queda por detrás del referente a 44,1 y 48 kHz (8 dB en el duro, 15 dB en el suave).
   Mejorarlo exige x8 o un antialiasing de orden mayor; se decidirá en la Fase 11 con medidas de CPU.
2. El limitador no es de pico real (true peak).
3. El modo x4 cuesta entre 0,8 y 1,4 % de CPU adicional por instancia; sin optimizar con instrucciones vectoriales todavía.
4. «Stereo Link» no aplica: el ducking usa una sola ganancia para los dos canales y el Ceiling va siempre enlazado.
5. La comparación A/B con compensación de volumen es parte de la interfaz (Fase 9).
6. Todo probado con señales sintéticas; sin escucha, sin DAW, sin 8 y 16 instancias, sin macOS.
