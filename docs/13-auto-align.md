# Detección de fase y Auto (Alineación): investigación y corrección

Hecho el 2026-12-20. Código: `src/dsp/phase/Alignment.h` (lo que corre en el audio), `src/dsp/phase/PhaseAnalysis.h`
(el análisis), `ApeScapeProcessor::autoAlignTick` (el proceso de Auto). Pruebas: `tests/AlignTests.cpp`
(`build\ApeAlignTests_artefacts\Release\ApeAlignTests.exe [rapido|real]`) y la parte de alineación de `tests/AdvancedTests.cpp`.

## 1. Cómo se midió el fallo

Una prueba nueva (`ApeAlignTests`) usa el plugin real por el mismo camino que un DAW: kick por el sidechain, bajo por la
entrada, se pulsa Auto, corren el audio y el temporizador de la interfaz, y se mide **con un cálculo independiente del
plugin** la coherencia en graves (por debajo de 160 Hz, 150 ms tras cada golpe) entre el kick y el bajo que sale. El antes
y el después se miden sobre los mismos golpes, con un segundo plugin idéntico al que no se le pulsa Auto. Lo mejor que se
puede conseguir en cada caso se calculó aparte por búsqueda exhaustiva (`tools/align_bruteforce.py`).

Con el código anterior fallaban **11 de 17 casos** (`research/measurements/align_tests_antes.txt`):

| Caso | Qué hacía | Coherencia |
|---|---|---|
| Bajo idéntico al kick, 4 ms tarde | ponía 15,85 ms de Delay | -0,29 → 0,14 |
| Bajo pluck de 60 Hz en contrafase | 14 ms, sin invertir | -0,38 → -0,29 |
| Bajo sostenido de 50 Hz | 4,15 ms | -0,15 → 0,27 |
| Bajo sin relación (97,3 Hz) | 18,63 ms | ≈ 0 |
| Ruido grave | 20 ms | ≈ 0 |
| Bajo idéntico desplazado 0,5–15 ms | acertaba, pero 0,04 ms corto | 1,00 |
| Sidechain en silencio | Auto se quedaba pulsado para siempre, sin aviso | — |

## 2. Causa raíz

El problema no era un solo fallo del algoritmo, sino varios a lo largo de la cadena:

1. **Captura.** Empezaba en la primera muestra del sidechain que pasara de 0,02, no en un ataque: si se pulsaba Auto con la
   cola de un kick sonando, grababa desde la mitad del golpe. Grababa un solo golpe (400 ms) y sin nada antes del ataque.
2. **Qué se buscaba.** El mayor |correlación| a 200 Hz entre 0 y 20 ms de retardo del bajo, en 400 ms normalizados con toda
   la energía (sobre todo bajo sin kick). Con kick y bajo distintos, esa curva es casi periódica (la frecuencia común
   domina): retrasar media onda equivale a invertir, y «el mayor valor» cae casi al azar entre lóbulos muy parecidos. Por eso
   confundía polaridad y retardo (14 ms en vez de invertir).
3. **Ventana y objetivo distintos de lo que se oye.** La ventana de 400 ms incluía sobre todo bajo sin kick: la propuesta podía
   ser buena para esa ventana y mala mientras suena el kick (el pluck acababa en -0,29).
4. **Sin validez.** Daba siempre el resultado por bueno: con ruido, sin relación o con el bajo tarde aplicaba un retardo arbitrario.
   El rango solo cubría retrasar el bajo; un bajo que llega tarde acababa «alineado» con un ciclo de otro sitio (15,85 ms).
5. **Sin comprobación** después de aplicar, y **sin plazo**: sin kick, el botón se quedaba pulsado.
6. **Aplicación.** El Delay se redondeaba a muestras enteras y los cambios se hacían con un fundido de 5 ms entre dos lecturas:
   si las dos están en contrafase (media onda del bajo), el fundido vacía el bajo a mitad de camino. Además, la línea de retardo
   solo recibía audio cuando el Delay era distinto de 0: al activarla por primera vez leía un búfer vacío (un hueco de silencio).
7. **El indicador** promediaba todo el tiempo, también entre golpes, donde lo que hace el bajo solo no dice nada de cómo suma con el kick.

Comprobado y **sin problemas**: el sidechain llega bien (bus 2, mono o estéreo, se promedian sus canales), el bajo es la mezcla de
la entrada principal, kick y bajo llegan a la vez (el DAW compensa los retardos de las pistas) y la captura va antes de cualquier
retardo del plugin; el tamaño de bloque no influye (la captura es muestra a muestra).

**Hallazgo aparte, no corregido:** el control **Fase** pasa el bajo por una red de fase (dos cadenas de pasa-todo). Entre sus dos
ramas hay 90° exactos, pero la propia red mueve la fase según la frecuencia: a 50 Hz, unos +145° respecto a la señal original;
a 80 Hz, +92°; a 200 Hz, -12°. Así que «Fase 180°» no equivale a invertir en graves, y al pasar de 0° a 1° el bajo cambia de golpe.
No hay forma de girar la fase de todo el espectro sin latencia. Auto no usa Fase (la deja a 0); el tooltip y el manual lo dicen.
Rediseñar ese control es una decisión aparte.

## 3. Cómo funciona ahora

### Captura (`AlignCapture`, hilo de audio, sin reservas de memoria)
- Detector de ataques: envolvente rápida (10 ms) contra lenta (60 ms); un ataque cuando la rápida supera 3 veces a la lenta y el
  kick pasa de -50 dBFS, con 100 ms de espera entre ataques. Pulsar a mitad de un kick no dispara: espera al siguiente.
- Guarda 80 ms antes y 180 ms después de cada ataque, de kick y bajo, hasta **8 golpes** (unos dos compases a 120 BPM).
  Termina sola con 8 golpes, a los 5 s del primero, o sin ninguno tras 4 s de audio.
- Hay **dos capturas**: a la entrada (kick y bajo sin procesar: para calcular la corrección) y a la salida de la alineación actual,
  antes del ducking (para medir el «antes» y el «después» con lo que realmente sale).

### Análisis (`estimateAlignment`, hilo de mensajes)
Para cada golpe, la correlación cruzada del kick (de 2 ms antes a 150 ms después del ataque) con el bajo, para desfases de -20 a +20 ms,
en dos bandas: **graves** (25–180 Hz, donde kick y bajo suman o se cancelan) y **banda ancha** (30 Hz–5 kHz). Se calcula por FFT, con
su versión analítica (para la fase), normalizada por la energía de cada tramo, y se suman los golpes (los que coinciden se refuerzan;
los que no, se anulan).

1. **¿Hay señal?** Kick y bajo por encima de -60 dBFS RMS en graves; si no, lo dice y no toca nada.
2. **¿Comparten forma de onda?** Si la correlación en banda ancha tiene un pico de al menos 0,5, sin otro pico por encima del 85 % de
   su altura y en el mismo sitio en al menos 3 de cada 4 golpes, es **el mismo sonido**. También lo es si eso pasa en graves con un
   pico de al menos 0,9 y sin rival por encima del 80 % (el mismo sonido filtrado, como una capa de sub). Entonces el **retardo** es
   el del pico, con fracciones de muestra (parábola por tres puntos) y la **polaridad** es su signo: dos correcciones distintas.
   Si el pico dice que el bajo llega tarde (más de 0,25 ms), se dice: no se puede adelantar sin latencia.
3. **Sonidos distintos** (o bajo tarde): se elige la polaridad y el Delay (0 a 20 ms) que maximizan la coherencia en graves menos
   **0,01 por milisegundo de retardo**: un retardo largo cambia cuándo suena el bajo (un flam), y eso la medida de fase no lo ve.
   Con el pluck, invertir sin retardo da 0,38 y el máximo absoluto, 0,42, pide 16 ms: se queda con invertir.
4. **¿Es fiable?** No se propone nada si la coherencia propuesta es menor que 0,2, si los golpes no están de acuerdo (consistencia
   ponderada menor que 0,5) o si la mejora sobre lo que hay es menor que 0,05 en graves (0,005 en banda ancha cuando es el mismo
   sonido: 0,5 ms ya es un filtro de peine audible).

### Auto (`autoAlignTick`, 15 veces por segundo)
Pulsar → grabar (la etiqueta muestra «escuchando… n/8») → analizar → aplicar Delay y polaridad (y Fase a 0) → esperar a que el Delay
termine de deslizar → grabar 4 golpes más a la salida («comprobando… n/4») → medir con la misma medida que decidió. Si no ha mejorado
(o, en graves, si kick y bajo no acaban sumando al menos 0,15), **se deshace**. Si el proyecto deja de sonar 3 s, termina y lo dice.
Si se suelta el botón, se cancela. La etiqueta da el resultado corto y su tooltip la explicación completa (modo, fase en graves, si el
bajo llega tarde, antes → después medido).

### Aplicación sin clics (`GlidingDelay`)
Retardo con fracciones de muestra (Lagrange de 6 puntos; con un número entero de muestras, la salida es exactamente la entrada
retrasada). Al cambiar, la lectura **se desliza** con velocidad limitada al 4 % (unos 0,7 semitonos mientras dura: 20 ms de cambio
tardan medio segundo) y suavizada; nunca hay un hueco ni un salto. Siempre está en la cadena (con 0 ms devuelve la muestra tal cual,
así que «todo apagado» sigue siendo exacto bit a bit). La polaridad sigue cambiando en una rampa de 4 ms, como antes.

### Indicador
La coherencia en graves solo se mide mientras suena el kick (su envolvente por encima del 10 % de su pico reciente); entre golpes
se queda donde estaba.

## 4. Resultados

### Señales controladas (`research/measurements/align_tests.txt`: 35 de 35)
| Caso | Resultado | Coherencia antes → después |
|---|---|---|
| Idénticas | «ya suman», no toca nada | 1,00 → 1,00 |
| Idénticas invertidas | invierte, 0 ms | -1,00 → 1,00 |
| Bajo adelantado 0,01 ms (media muestra) | no toca nada | 1,00 → 1,00 |
| Bajo adelantado 0,5 / 1 / 3,7 / 8,25 / 15 / 19,5 ms | ese retardo exacto (error < 0,005 ms) | hasta 1,00 |
| Adelantado 2,4 ms e invertido | 2,40 ms e invierte | -0,35 → 1,00 |
| Bajo 4 ms tarde | lo detecta y lo dice; 1,59 ms e invertido (mejora parcial) | -0,29 → 0,55 |
| Pulsar a mitad de un kick | espera al siguiente: 5,00 ms | -0,50 → 1,00 |
| Kick de ataque lento (15 ms) | 3,00 ms | 0,17 → 1,00 |
| Fase girada a 90° antes | la deja a 0 y alinea | 0,85 → 1,00 |
| Pluck 60 Hz en contrafase | invierte, sin retardo | -0,38 → 0,38 (máximo posible 0,42 con 16 ms) |
| Pluck 6 ms detrás | invierte | -0,39 → 0,39 |
| Bajo sostenido 50 Hz | 6,17 ms (menos de media onda) | -0,15 → 0,35 (máximo posible 0,35) |
| Bajo sin relación / ruido / sin graves | lo dice y no toca nada | sin cambio |
| Sidechain en silencio, desconectado, a -70 dB | «no llega ningún kick», no toca nada | sin cambio |
| Proyecto parado / plugin sin preparar | termina solo (3 s) y lo dice | — |
| 44,1 / 48 / 96 kHz × bloques de 64 / 441 / 2048 | 6,30 ms e invertido en los 9 | 0,55 → 1,00 |

### Material real (`research/measurements/align_tests_material_real.txt`)
Loops y one-shots de la biblioteca del usuario (Splice), a -6 dBFS, 14 s. Se comprueba que nunca empeora, que con el bajo invertido
o adelantado 2,5 ms acaba igual de bien, y que si cambia algo la mejora es real.
- **Bajo eléctrico, synth bass y bajo house** contra kicks reales: lo mejor posible en todo el loop es 0,04–0,11. Las notas cambian
  y no hay una fase fija con el kick: Auto dice «sin relación de fase clara» y no toca nada. Es la respuesta correcta.
- **808** contra kick: invierte (-0,17 → 0,17; máximo posible 0,198). Con el bajo invertido dice «ya suman»; adelantado 2,5 ms,
  1,25 ms e invierte, y llega al mismo resultado.
- **Kick y su capa de sub** (el mismo kick filtrado a 150 Hz, 3,3 ms antes y en contrafase): lo reconoce como el mismo sonido en
  graves, invierte y alinea (1,71 ms: el filtro retrasa sus graves ~1,5 ms) → coherencia 0,997.

### Ableton Live 12 Suite, en tiempo real (2026-12-20)
Versión instalada con su instalador; Ableton a 48 kHz (MME, salida Bluetooth, búfer de 4096 muestras). Dos pistas de audio sin Warp;
apeSCape en la del bajo con «Sidechain: 3-A kick 120, Post FX». Se lanzó la escena y se pulsó Auto en la ventana del plugin.
- **Kick sintético + el mismo kick 3,7 ms antes e invertido:** Auto puso **3,70 ms e invertido**; la luz pasó de -0,14 a +1,00;
  la etiqueta: «Auto: 3,70 ms · invertido, coherencia 0,231 → 1,000» (banda ancha, comprobado tras aplicar).
- **Kick real + 808 real (105 BPM):** «escuchando… 7/8» durante la escucha; resultado **0,00 ms e invertido**, «coherencia -0,230 →
  0,182», lo mismo que en las pruebas sin DAW. Captura: `docs/capturas/ableton_auto_808.jpg`.
- **Clip ya terminado (sidechain en silencio):** «Auto: no llega ningún kick» a los 4 s, sin tocar nada.

### Resto
- Pruebas del núcleo, de salida, de compatibilidad con DAW (incluidas las reservas de memoria en el hilo de audio) y de interfaz:
  todas pasan, también con AddressSanitizer (`build_asan.bat`, que ahora incluye `ApeAlignTests rapido`). Validador de Steinberg:
  537 de 537 (`research/measurements/vst3_validator.txt`).
- La prueba con material real se pasó dos veces seguidas con el mismo resultado (todo correcto).
- CPU por defecto: 0,42 % de un núcleo (antes 0,35 %), por tener el Delay siempre en la cadena y el indicador siguiendo al kick
  (`research/measurements/bench_auto_align.txt`).

## 5. Bajos con melodía y fase golpe a golpe (2026-12-20, segunda parte)

El usuario vio que con un bajo que cambia de nota no funcionaba, y que a veces tampoco con un bajo que repetía nota. Se midió
con el plugin real y bajos sintéticos (`ApeAlignTests notas`, `research/measurements/align_tests_notas.txt`) con una medida
nueva: la **fase en graves ponderada por lo que suenan los dos a la vez**, +1 en fase y -1 en contrafase. La coherencia normalizada
por energías castiga que el ducking quite el bajo al principio del golpe aunque estén en fase. También se calcula el **techo**:
el mejor giro de fase constante en cada golpe, lo máximo que puede dar una corrección por golpe.

### Causas
- **Límite físico.** Si la nota del bajo no es la del cuerpo del kick (50 Hz), su diferencia de fase gira sola (41 Hz: una vuelta
  cada 110 ms). Ningún ajuste puede tenerlos en fase todo el golpe; el techo con melodías es 0,38–0,49.
- **Auto** pone un único ajuste: con melodías no puede servir. Además medía el ataque del kick sin ducking, no lo que suena: con
  la misma nota a 55 Hz «corregía» (-0,31 → 0,46 en su medida) y lo que sonaba apenas cambiaba (-0,21 → -0,13).
- **Bajo de oscilador libre** (misma nota, fase distinta en cada golpe): ningún ajuste fijo vale; Auto decía «sin relación».
- **Adaptive** (la función para esto) tenía: su medida sin acotar (dos senos en fase daban 2,47, así que sus umbrales no
  significaban lo que decían); conmutaba entre el bajo directo y el bajo girado (que en graves tienen fases distintas); al girar 180°
  interpolaba seno y coseno y vaciaba el bajo a mitad de camino; solo actuaba si la etapa 1 bajaba el bajo más de 20 dB; y solo
  veía su ventana de anticipación, sin tener en cuenta que la fase sigue girando después.

### Cambios
- **Adaptive** (`src/dsp/adaptive/Adaptive.h`): detecta cada golpe del kick, decide cuando el bajo vuelve del ducking (10 % de lo
  que bajó; en el golpe si apenas baja), con la medida normalizada a ±1; mide el giro de la fase en cuatro cuartos de la ventana y
  lo prolonga (con el decaimiento del kick) para elegir el giro que mejor suma en todo el golpe; con Adaptive el bajo pasa siempre
  por la red de fase, y la parte original de la Mezcla también (sin filtro de peine); el giro se desliza por el camino corto
  (media vuelta en 10 ms) sin perder volumen. Un impulso sale hasta 3 muestras más tarde por la red (pasa-todo), sin latencia nueva.
- **Auto**: mide la salida del plugin antes del Ceiling (lo que suena, con ducking, multibanda y mezcla), en 250 ms tras cada golpe,
  con la fase ponderada; propone un **cambio** sobre lo que ya hay (también puede acortar el Delay) y respeta la Fase manual. Si cada
  golpe tiene relación pero distinta, dice «la fase cambia en cada golpe: usa Adaptive»; «ya suman bien» solo si lo que suena llega a 0,3.
- **La luz** mide lo mismo que Auto: lo que suena.

### Resultados (fase en graves, 250 ms tras cada golpe; etapa 1 Clásica al 100 %)
| Bajo | Sin nada | Techo | Adaptive (peor golpe) | Auto |
|---|---|---|---|---|
| Misma nota 55 Hz, ataque en cada golpe | -0,21 | 0,42 | 0,42 (0,41) | 2,67 ms e invierte → **0,42** |
| Misma nota 55 Hz, oscilador libre | 0,01 | 0,46 | 0,42 (0,39) | «usa Adaptive» |
| Misma nota 50,3 Hz, oscilador libre | -0,03 | 0,91 | 0,83 (0,81) | «usa Adaptive» |
| Melodía 41–73 Hz, una nota por golpe, ataque | -0,23 | 0,38 | 0,29 (-0,08; sin nada -0,82) | 1,85 ms e invierte → 0,30 |
| La misma melodía, oscilador libre | 0,03 | 0,38 | 0,30 (-0,19; sin nada -0,69) | «usa Adaptive» |
| Melodía a corcheas, notas a contratiempo | -0,15 | 0,49 | 0,31 (-0,07) | invierte → 0,19 |
| Melodía, cada nota 20 ms antes del kick | -0,22 | 0,38 | 0,26 (-0,09) | 2,17 ms e invierte → 0,29 |

Con material real (`ApeAlignTests real`, loops de Splice del usuario; fase en graves, sin Adaptive → con Adaptive, techo, peor golpe):

| Pareja | Sin → con Adaptive | Techo | Peor golpe |
|---|---|---|---|
| Synth bass 120 + kick | 0,05 → 0,19 | 0,36 | -0,34 → -0,19 |
| Bajo house 128 + kick | 0,05 → 0,16 | 0,36 | -0,67 → -0,31 |
| Synth bass 125 + kick | -0,01 → 0,10 | 0,26 | -0,66 → -0,25 |
| 808 105 + kick | -0,12 → 0,11 | 0,40 | -0,59 → -0,70 (un golpe algo peor) |
| Bajo eléctrico 120 + kick | 0,04 → 0,04 (no hace nada) | 0,21 | -0,45 → -0,32 |

Con bajos reales el margen es pequeño (techos de 0,2 a 0,4: sus notas casi nunca son la del kick) y Adaptive gana entre un tercio
y la mitad de él; en el 808, un golpe acaba 0,11 peor que sin él. La comprobación exige no empeorar la media, mejorarla si hay
margen (techo de 0,3 o más) y que ningún golpe acabe más de 0,15 peor.

En Ableton Live 12, en tiempo real (versión instalada, kick sintético a 120 BPM, clips sin Warp, sidechain desde la pista del kick):
con la misma nota a 55 Hz y la misma fase en cada golpe, Auto puso «2,67 ms · invertido, coherencia -0,243 → 0,431», igual que en
las pruebas; con la melodía de oscilador libre dijo «la fase cambia en cada golpe: usa Adaptive» y no tocó nada
(`docs/capturas/ableton_auto_usa_adaptive.jpg`). En esta sesión los clics de ratón no llegaban a la ventana del plugin y se pulsó
Auto por accesibilidad; no se pudo cambiar Interacción a Adaptive desde el ratón, así que Adaptive no se ha escuchado en Ableton.

Las 18 comprobaciones de `ApeAlignTests notas` pasan: Adaptive mejora al menos 0,2, llega al 60 % del techo (80 % con la misma
nota) y su peor golpe es mejor que sin él; lo que aplica Auto mejora lo que suena; con oscilador libre remite a Adaptive.

## 6. Límites conocidos
- Probado en Ableton Live 12 (Windows) con un solo dispositivo de audio y búfer grande; no en otros DAW ni en macOS.
- Kick y bajo distintos: el criterio es la suma en graves mientras suena el kick; cada milisegundo de retardo cuesta 0,01. Es una
  decisión de diseño (preferir no mover el bajo en el tiempo), no una medida.
- Un 808 largo que se solapa con el siguiente (sin bajar de nivel entre golpes) puede no dar ataques claros: Auto diría «no llega ningún kick».
- Deslizar el Delay cambia el tono del bajo un instante (como mucho un 4 %); invertir la polaridad pasa por cero en 4 ms.
- El control Fase no es un giro limpio en graves (ver arriba).
