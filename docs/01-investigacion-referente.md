# Fase 1 · Investigación del referente

Referente: **MULTISTAGE SIDECHAIN** de HAKUNA AUDIO, edición TRIAL **1.6.2**, VST3, instalada en el PC de desarrollo.
Fecha de las medidas: 2026-11-15. Equipo: Intel i9-11980HK, Windows 10 LTSC 21H2.

Cada dato lleva su categoría:

- **A** — documentado (manual 1.x o página oficial).
- **B** — medido por nosotros usando el plugin instalado como lo usa un DAW (host propio `tools/refprobe`, sin abrir ni analizar el binario).
- **C** — implementación interna desconocida. Lo que se diga aquí es hipótesis y está marcado como tal.

Los datos en bruto están en `research/measurements/ref_info.txt` y `ref_medidas.txt`, y se regeneran con
`python tools/refprobe/measure_ref.py <RefProbe.exe> <plugin.vst3> research/measurements`.

## 1. Lo que es el producto

Cuatro etapas de ducking en serie sobre el bajo, disparadas por tempo, MIDI o audio; alineación kick/bajo (Delay, Phase, polaridad,
Auto); tres modos excluyentes (Adaptive, Spectra, RingMod); True Multiband de tres bandas; Mono Maker y Ceiling. (A)

- Buses: entrada estéreo, **sidechain estéreo**, salida estéreo; entrada MIDI. (B)
- **58 parámetros**; todos automatizables menos *Manual PDC Offset* y *Output Ceiling*. (B)
- Formatos: VST3 y CLAP en Windows; VST3, CLAP y dos AU en macOS (uno para Logic, otro «FX» para Ableton). (A)
  En este PC solo está instalado el VST3: la carpeta CLAP del sistema está vacía. (B)

## 2. Latencia medida

Impulso por la entrada principal, etapa 1 apagada. «Declarada» es lo que el plugin comunica al DAW; «medida» es el retardo real del impulso.

| Módulo | Documentado (A) | Declarada = medida a 48 kHz (B) | A 44,1 / 88,2 / 96 kHz (B) |
|---|---|---|---|
| Sync | ninguna | 0 | — |
| MIDI | ninguna | 0 | — |
| Audio | 8 ms compensados | 384 muestras (8,000 ms) | 353 / 706 / 768 (8,0 ms en todas) |
| Spectra | sin latencia añadida | 0 | — |
| RingMod | «unos 3 ms» | 128 muestras (2,667 ms) | 128 / 128 / 128: **fija en muestras**, no en ms |
| Adaptive | 200 ms | 9600 muestras (200,000 ms) | 8820 / 17640 / 19200 (200 ms exactos) |
| Ceiling (los tres modos) | «unos 8 ms» | 368 muestras (7,667 ms) | 349 / 569 / 608 (7,91 / 6,45 / 6,33 ms): **no es constante** |
| True Multiband 6/24/48 dB | — | 0 | — |
| Mono Maker | — | 0 | — |
| Align Delay 10 ms | «retiene la señal procesada» | declarada 0, **medida 480 muestras** | — |
| Phase 90° | «gira sin retrasar» | 0 (pico desplazado 2 muestras) | — |

Conclusiones:

- En todos los casos la latencia declarada coincide con la real: el PDC del DAW queda exacto. (B)
- El *Align Delay* es un retardo musical deliberado y no se declara al DAW. (B)
- La latencia del Ceiling varía con la frecuencia de muestreo. Hipótesis (C): suma de una anticipación en ms y de filtros de
  sobremuestreo de longitud fija en muestras.
- Spectra no añade latencia, así que no puede ser una STFT convencional con solapamiento. Hipótesis (C): banco de filtros o EQ dinámico en el dominio temporal.

## 3. Etapas y envolventes

| Aspecto | Dato | Cat. |
|---|---|---|
| Etapas | 4 en serie; cada una con On, Mix, Rate, Shape, Tension, Position | A + B |
| Mix | 0–100 %. Ganancia = 1 − mix × (1 − forma): con 50 % el mínimo es 0,500 | B |
| Rate | **solo 4 valores: 1/1, 1/2, 1/4, 1/8**. No hay puntillos ni tresillos | B |
| Shape | 10 valores: 9 de fábrica + Custom | A + B |
| Tension | 0–100, defecto 50; dobla la recuperación sin mover su inicio | B |
| Position | −0,75 a +0,75 ciclos | B |
| Custom Shape inicial | línea plana al 50 % de ganancia | B |
| Valor por defecto | etapa 1 activa al 100 %, etapas 2–4 apagadas, todas a 1/4 | A + B |
| Continuidad | cambio máximo de ganancia 0,0202 por muestra a 48 kHz (de 1 a 0 en ≈ 1 ms), también en el cierre del ciclo | B |
| Tamaño de bloque | resultado idéntico con 32, 64, 128, 256, 512 y 1024 muestras (± 1 muestra) | B |
| Transporte parado | sigue el tempo del DAW igualmente | A |

Formas de fábrica (A, nombres del manual; B, la descripción medida de cada una en un ciclo de negra):

| N.º | Nombre | Comportamiento medido |
|---|---|---|
| 1 | Classic | cae a 0 en el 2 % del ciclo, recupera hacia el 40 % |
| 2 | Classic Tight | igual, recuperación más temprana (99,8 % al 40 %) |
| 3 | Loose | recuperación lenta, llega a 1 hacia el 60 % |
| 4 | Short* | a nivel completo y corte a 0 a mitad de ciclo |
| 5 | Sub Bass* | a 0 casi todo el ciclo con un pico tardío (0,77 al 80 %) |
| 6 | Brick Wall | a 0 hasta el 20 %, sube rápido al 40 % |
| 7 | Tail Cut* | vuelve muy pronto (88 % al 15 % del ciclo) |
| 8 | Tail Control* | a 0 hasta el 40 %, vuelta casi instantánea |
| 9 | Creative* | a nivel completo y fundido largo hasta 0 |

\* El orden del parámetro no coincide con el orden de los nombres del manual (las formas 4, 5, 7, 8 y 9 medidas no encajan con la
descripción de su posición). **Pendiente de comprobar en la interfaz** qué nombre lleva cada valor. No copiamos estas curvas:
las de apeSCape son propias.

## 4. Disparo

| Aspecto | Dato | Cat. |
|---|---|---|
| Modos | Sync, MIDI, Audio | A + B |
| MIDI | cada note-on dispara; la ganancia baja de 0,5 a las 33 muestras de la nota (0,7 ms a 48 kHz), 0 de latencia | B |
| Audio · anticipación | 8 ms. Con un kick sintético el ducking pasa de 0,5 **93 muestras (1,9 ms) antes** del inicio del kick en Classic y Complex, y 109 (2,3 ms) antes en Dense, ya compensado | B |
| Algoritmos | la lista tiene 7 entradas: Classic (1.5), Balanced (1.5.1), Dense (1.5.1), Classic, Complex, Dense (las antiguas, por compatibilidad). Defecto: Classic | B |
| Sensitivity | 0–100 %, escala no lineal | A + B |
| Source | Sidechain o Main | A + B |
| Threshold | −96 a +12 dB, defecto −30 dB (no aparece en el manual) | B |
| Detail | 0–100 %, defecto 50 (no aparece en el manual) | B |
| High-Pass | Off–2 kHz, defecto 25 Hz | B |
| Low-Pass | 200 Hz–Off, defecto Off | B |
| Min Interval | 2–250 ms, defecto 8 ms | B |
| Attack Group | 0–80 ms, defecto 20 ms | B |
| Shift | ±4 ms | A + B |
| Manual PDC Offset | ±500 ms, solo Sync, no automatizable | A + B |
| Cómo decide el detector qué es un kick | desconocido | C |

## 5. Multibanda, alineación y modos

| Aspecto | Dato | Cat. |
|---|---|---|
| True Multiband | etapa 1 = graves, 2 = medios, 3 = agudos, 4 = suma | A |
| Cruces | 1.º: 25 Hz–12,7 kHz (defecto 100 Hz); 2.º: 31,5 Hz–16 kHz (defecto 500 Hz); separación mínima 1/3 de octava | A + B |
| Pendientes | 6, 12, 24, 48 dB/oct (defecto 24) | A + B |
| Reconstrucción | energía del impulso conservada (1,0000) en todas las pendientes; el pico baja a 0,895 (24 dB) y 0,814 (48 dB) y queda en 1,000 con 6 dB. La suma es **pasa-todo, no de fase lineal**, salvo a 6 dB | B |
| Tipo de filtro | desconocido. Hipótesis: IIR de fase mínima (familia Linkwitz-Riley) con compensación de fase entre bandas | C |
| Band Solo | Off, Low, Mid, High | A + B |
| Multibanda antiguo de una banda | Band, Crossover 0–250 Hz, Slope 6/12/24, Solo: se conserva por compatibilidad con la 1.0 | A + B |
| Align Delay | 0–20 ms | A + B |
| Phase Rotation | 0–360°; conserva la energía del impulso y no añade latencia: giro de fase tipo pasa-todo | A + B |
| Polarity | Off/On | A + B |
| Auto (A) | una pulsación: fija Delay y polaridad una vez | A |
| Lámpara de coherencia | lee la cola del kick contra el bajo que vuelve, una vez por ducking de la etapa 1 | A |
| Adaptive | corrige por nota mientras la etapa 1 tiene el bajo a −20 dB o menos; nunca invierte polaridad; necesita Mix ≥ 90 %; 200 ms | A |
| Spectra | Amount 0–100 % (defecto 50); a 100 corta hasta 24 dB las frecuencias del kick; sin latencia | A + B |
| RingMod | Amount 0–100, Smooth 0–100; a 100, un kick a 1/4 de escala cancela el bajo | A + B |
| Exclusión | Adaptive, Spectra y RingMod se excluyen entre sí; con Spectra o RingMod, Delay/Phase/Ø quedan en suspenso | A |
| Algoritmos de Auto, Adaptive, Spectra y RingMod | desconocidos | C |

## 6. Salida, visualización y gestión

| Aspecto | Dato | Cat. |
|---|---|---|
| Mono Maker | hasta 150 Hz (defecto 120 Hz, apagado), al final de la cadena, antes del Ceiling | A + B |
| Ceiling | Off, Limiter, Soft Clip, Hard Clip; techo fijo en 0 dBFS, sin control de nivel | A + B |
| Ceiling con un impulso a escala completa | Limiter lo deja en 1,000; Soft Clip en 0,947; Hard Clip en 0,992 | B |
| Scope | salida (verde) y kick (gris); guías 0/−6/−12/−24 dBFS; SUM; Span 1/8–2/1; Zoom 0,25x–32x | A |
| Medidores | pico de kick y de salida | A |
| Presets | globales (todo el plugin) y de forma (hasta 48 caracteres); renombrar y borrar; compartidos entre proyectos y formatos | A |
| Custom Shape | puntos ilimitados, rectas y un control de curva por segmento, snap, undo/redo, reset | A |
| UI | escala 25–200 %, redimensionable desde la esquina | A |
| CPU (ajustes por defecto, 1 instancia, 1 hilo) | 1,93 % de tiempo real a 48 kHz/256; 4,36 % a 96 kHz/32 | B |

## 7. Matriz: referente frente a apeSCape

| Función | Referente | apeSCape (propuesta) |
|---|---|---|
| Etapas | 4 en serie | 4 en serie; además Mix global Dry/Wet |
| Divisiones | 1/1, 1/2, 1/4, 1/8 | 15: de 2/1 a 1/32, con puntillo y tresillo |
| Formas de fábrica | 9 + Custom | 12 propias + Custom |
| Editor | rectas + una curva por segmento | igual, más curvatura continua, importar/exportar, biblioteca con favoritos y carpetas |
| Disparo MIDI | note-on | note-on con velocity → profundidad, duración de nota opcional, retrigger |
| Detector de audio | 3 algoritmos + avanzados | 3 algoritmos propios; profundidad según la fuerza del golpe; anticipación ajustable (0–8 ms) |
| Multibanda | IIR, suma pasa-todo | dos modos: **mínima latencia** (IIR) y **fase lineal** (FIR, latencia declarada) |
| Asignación banda/etapa | fija | fija por defecto, reasignable |
| Alineación | Delay, Phase, Ø, Auto | igual, más medidor de correlación numérico y Auto que también propone Phase |
| Adaptive | 200 ms fijos | objetivo: anticipación menor y configurable (por demostrar) |
| Spectra | Amount | Amount, techo de atenuación, resolución, recuperación, foco de frecuencia; modo sin latencia y modo de alta resolución |
| RingMod | Amount, Smooth | igual, con filtro de continua y limitación de picos |
| Mono Maker | hasta 150 Hz | hasta 300 Hz, más Width por encima del cruce |
| Ceiling | techo fijo 0 dBFS, ~8 ms | techo ajustable, modo sin anticipación y modo con anticipación, medidor True Peak |
| Scope | salida + kick + SUM | igual, más lectura de fase/coherencia y envolventes superpuestas |
| A/B | no | A/B con compensación de volumen |
| Idioma | inglés | español |

Cada mejora tiene que justificar su coste de CPU y latencia al implementarla; las que no lo hagan se quedan fuera.

## 8. Pendiente de comprobar con el plugin instalado

1. Correspondencia entre los 10 valores de Shape y los nombres del manual (hay que mirarlo en la interfaz).
2. Tooltips de todos los controles y presets de fábrica, si los trae.
3. Respuesta en frecuencia y fase de cada pendiente de cruce (barrido), y comportamiento al mover un cruce en reproducción.
4. Spectra: qué bandas atenúa y con qué tiempos, con kick y bajo reales.
5. RingMod: forma de la ganancia en función del kick para varios Amount/Smooth; aliasing.
6. Auto: qué Delay y polaridad elige ante desfases conocidos; repetibilidad.
7. Adaptive: tamaño y momento de las correcciones con un bajo que cambia de nota.
8. Ceiling: distorsión armónica, aliasing y tiempo de recuperación de cada modo.
9. Detector: dobles golpes, redobles, percusión compleja y hats con material real (el kick sintético no basta).
10. Si la suavización de 1 ms es fija en tiempo o en muestras (solo medida a 48 kHz).
11. Cambio de latencia durante la reproducción en Ableton Live 12, y en los demás DAW cuando estén disponibles.
12. La versión CLAP del referente (no está instalada).

Limitación a tener presente: la edición instalada es un trial de 7 días (instalado el 2026-11-15; según el manual, los días cuentan desde la activación).
Las medidas pendientes hay que hacerlas antes de que caduque.
