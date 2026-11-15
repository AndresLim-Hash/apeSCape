# Fase 6 · Motor DSP básico

Estado a 2026-11-15. Cuatro etapas, envolventes, y disparo Sync, MIDI y Audio. Todo lo que figura como verificado tiene una
prueba en `tests/DspTests.cpp` (se ejecuta con `build\ApeDspTests.exe`) o una medida en `research/measurements/comparativa_fase6.txt`.

## Qué hay

| Módulo | Archivo | Contenido |
|---|---|---|
| Formas | `src/dsp/envelope/Shape.h` | 12 formas de fábrica propias, forma personalizada por etapa (puntos ilimitados, recta o curva por segmento), control Curva que deforma el tiempo del ciclo, buzón sin bloqueo para entregar formas al audio |
| Etapa | `src/dsp/core/StageEngine.h` | ciclo en bucle (Sync) o un ciclo por disparo (MIDI y Audio), suavizado de 1 ms |
| Detector | `src/dsp/detector/TransientDetector.h` | tres algoritmos, filtros paso alto y paso bajo, umbral, sensibilidad, separación mínima |
| Motor | `src/dsp/Engine.h` | cuatro etapas en serie, anticipación del modo Audio, profundidad según velocity o fuerza del golpe |
| Plugin | `src/plugin/PluginProcessor.*` | 38 parámetros con identificador estable, formas personalizadas guardadas en el proyecto |

Formas de fábrica: Clásica, Ceñida, Suelta, Larga, Muro, Golpe, Suave, Doble, Corte de cola, Fundido, Oleada, Puerta.
Divisiones: 15, de 2/1 a 1/32, con puntillo (P) y tresillo (T).

## Decisiones de comportamiento

- **MIDI y Audio hacen un ciclo por disparo** y después la ganancia vuelve a 1, aunque la forma acabe abajo. Un disparo durante un ciclo lo reinicia.
- **Posición** desplaza el ciclo en Sync; en MIDI y Audio solo retrasa el comienzo (valores positivos).
- **MIDI Mantener nota**: mientras la nota está pulsada, el ciclo espera en el punto más bajo de la forma y sigue al soltarla.
- **Velocity a profundidad** y **Profundidad según golpe**: una nota o un golpe flojo atenúan menos. La fuerza de un golpe se mide
  contra el más fuerte de los últimos segundos.
- **Anticipación** (0–8 ms, 5 ms por defecto) es la latencia del modo Audio. El ducking se dispara 3 ms antes del golpe cuando la
  anticipación lo permite; **Desplazar** (±4 ms) lo mueve.

## Cómo funciona el detector

Compara dos envolventes de la señal filtrada. La rápida sube al instante y mantiene cada pico unos milisegundos, para no tomar
los semiciclos de un kick grave por golpes nuevos. La lenta sube despacio y baja con la señal: representa lo que ya estaba
sonando. Hay golpe cuando la rápida supera a la lenta por un margen (de 12 dB con sensibilidad 0 % a 1,5 dB con 100 %) y al umbral.

| Algoritmo | Mantenimiento / caída / referencia | Para qué |
|---|---|---|
| Clásico | 12 / 15 / 40 ms | kicks aislados y patrones normales |
| Complejo | 20 / 20 / 60 ms, más una segunda vía solo con graves (< 180 Hz) y ventana de agrupación | percusión por capas, ataques irregulares |
| Denso | 7 / 6 / 14 ms | redobles rápidos |

Por defecto la detección escucha de 30 a 250 Hz: por eso los hats no disparan.

## Resultados verificados

Pruebas del núcleo a 44,1 / 48 / 88,2 / 96 kHz: todas pasan.

- Sync, MIDI y Audio dan el mismo resultado con bloques de 32, 256, 512 y 37 muestras.
- Sin discontinuidades: el cambio de ganancia nunca supera el límite de 1 ms.
- Mix 0 % deja la señal intacta bit a bit. Latencia 0 en Sync y MIDI.
- MIDI: el ducking empieza en la muestra de la nota y está completo a los 3 ms.
- Audio: el retardo medido coincide con la latencia declarada.

Comparación con el referente, los dos como VST3 en el mismo host, 48 kHz:

| Medida | Referente | apeSCape |
|---|---|---|
| Kick, doble golpe, redoble hasta fusas, golpes cada vez más flojos | todos detectados (3 algoritmos) | todos detectados (3 algoritmos) |
| Kick + hats | 16/16; Dense 19/16 | 16/16 en los tres |
| Latencia del modo Audio | 8,00 ms | 5,00 ms |
| El ducking cruza el 50 % antes del kick | 1,94 ms antes | 1,48 ms antes |
| MIDI: de la nota al 50 % | 0,69 ms | 1,02 ms |
| CPU Sync, 48 kHz / 256 | 1,60 % | 0,20 % |
| CPU Audio, 96 kHz / 32 | 4,62 % | 0,60 % |

La CPU no es una comparación de producto: el referente lleva todos sus módulos y apeSCape, de momento, solo las etapas y el disparo.
Hardware: i9-11980HK, 1 instancia, 1 hilo.

## Limitaciones conocidas

1. **Golpe sobre la cola del anterior** (doble kick a 90 ms): el detector lo encuentra, pero tarda hasta 4,6 ms en decidir, frente
   a ~1 ms en un golpe aislado, porque el golpe nuevo y la cola se cancelan al principio. En ese caso el ducking llega tarde.
2. **Solo se ha probado con señales sintéticas.** No dicen cómo se comporta con kicks reales, percusión acústica o mezclas.
   Es la prueba más importante que falta, y es de escucha.
3. Complejo y Denso se distinguen de Clásico en las constantes y en la vía de graves, pero con estas señales dan el mismo resultado:
   su ventaja está sin demostrar.
4. El guardado y la carga de formas personalizadas en el proyecto está escrito pero **sin probar** (no hay todavía forma de editarlas).
5. No hay interfaz propia: el plugin muestra la lista genérica de parámetros. El editor de envolventes es la Fase 9.
6. No se ha medido con 8 y 16 instancias ni en un DAW con audio real.
7. No hay patrones MIDI personalizados dentro del plugin: dispara con las notas que le envíe el DAW.
