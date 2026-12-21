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

## 6. Aprender: 4 u 8 compases analizados de antemano (2026-12-20, tercera parte)
Petición: guardar 4 u 8 compases de cada proyecto, analizarlos y decidir con eso la fase de kick y bajo.

**Qué hace.** Es parte de Adaptive (`src/dsp/adaptive/Learned.h`, `Adaptive.h`). Con el transporte en marcha graba, en bandas de
1 ms y en tiempo de salida, el producto kick·bajo de lo que suena (con el ducking de la etapa 1). En cada golpe, en el fondo del
ducking, apunta la posición musical y lo que se ve en la ventana de anticipación (sin ducking): una referencia de fase y una
huella (cuánto gira la fase entre cuartos de la ventana, es decir, la nota del bajo respecto a la del kick). Fuera del hilo de
audio calcula, por golpe, la suma del cuerpo del golpe (250 ms) relativa a esa referencia. Al reproducir, si la posición y la
huella coinciden, el giro sale de lo visto más lo aprendido y se aplica en el fondo del ducking; si no coinciden, decide Adaptive
como siempre. La tabla (unos KB, sin audio) va en el estado del proyecto, no en presets ni en A/B.

**Lo que hubo que corregir por el camino** (medido, cada paso en `ApeAlignTests aprender`):
1. Elegir el giro para el tramo hasta el golpe siguiente (500 ms) no sirve: con dos notas distintas la fase da varias vueltas y
   casi nada suma (0,12–0,14). El tramo que coincide con lo que se oye es el cuerpo del golpe: probados 150, 250, 300 y 400 ms,
   250 ms es el que lleva lo aprendido al máximo con golpes idénticos (0,42 de 0,42).
2. La medida interna de Adaptive multiplica el kick tal cual por el bajo: lleva un término a la frecuencia suma (~105 Hz) que en
   250 ms desvía el giro. Primero se probó pasar kick y bajo por dos redes de fase iguales, pero su fase crece con el logaritmo
   de la frecuencia y con notas lejanas tuerce la relación decenas de grados. Lo que queda: se graba el producto tal cual y,
   al analizar (fuera del hilo de audio), un paso bajo de 55 Hz de fase cero (hacia delante y hacia atrás) quita la frecuencia
   suma sin mover la fase. Adaptive en directo sigue con su medida: con la de redes bajaba (20 ms antes: 0,26 → 0,20).
3. La huella tiene que ser estricta: con 35° de margen confundía 49 Hz con 46,2 Hz y aplicaba un giro 250° equivocado en uno de
   cada cuatro golpes. Ahora compara el giro por cuarto (9°) y del segundo cuarto al último (11°): 0,6 Hz de diferencia ya no
   coinciden. Referencia y huella salen de la parte final de la ventana: justo tras el golpe la red arrastra la nota anterior.
4. El giro de un golpe sigue sonando al principio del siguiente si ese lo decide Adaptive (que cambia cuando el bajo vuelve,
   ~120 ms después): con el 808 real, lo aprendido dejaba en contrafase el golpe más fuerte del compás (0,47 → -0,36) y la media
   quedaba por debajo de Adaptive (0,08 frente a 0,15). Ahora ese tramo entra en el cálculo: 0,20.
5. Donde Adaptive en directo ya acertaba (lo aprendido no gana 0,03 o más en el tramo), ese golpe lo sigue decidiendo él: con
   55 Hz de oscilador libre, lo aprendido quedaba 0,04 por debajo.
6. Adaptive no tenía en cuenta la polaridad ni el Delay al elegir el giro. Medido con la melodía de ataque: sin nada 0,29; con
   Ø, antes -0,29 (peor golpe -0,79: elegía justo el giro que más resta) y ahora 0,30; con 4 ms de Delay, antes -0,01 y ahora
   0,31. Ahora analiza el bajo tal como suena (con su polaridad y su Delay).

**Resultados** (kick sintético a 120 BPM, 8 compases aprendidos de 1 a 17 s, medida de 18 s en adelante; coherencia en graves
tal como suena y % del tiempo en fase):

| Bajo | Sin nada | Adaptive | Aprendido | Máximo (un giro por golpe) | Golpes reconocidos |
|---|---|---|---|---|---|
| Misma nota 55 Hz, ataque | -0,21 (36 %) | 0,42 (77 %) | 0,42 (77 %) | 0,42 (75 %) | 36 de 36 |
| Misma nota 55 Hz, oscilador libre | 0,01 (51 %) | 0,42 (79 %) | 0,42 (76 %) | 0,46 (80 %) | 36 de 36 |
| Melodía, una nota por golpe, ataque | -0,23 (38 %) | 0,29 (67 %) | 0,32 (68 %) | 0,37 (74 %) | 36 de 36 |
| Melodía, oscilador libre | -0,03 (49 %) | 0,30 (68 %) | 0,30 (68 %) | 0,38 (73 %) | 8 de 36 |
| Melodía a corcheas, a contratiempo | -0,08 (44 %) | 0,20 (60 %) | 0,28 (66 %) | 0,36 (69 %) | 36 de 36 |
| Melodía, notas 20 ms antes del kick | -0,22 (40 %) | 0,26 (66 %) | 0,33 (71 %) | 0,38 (72 %) | 36 de 36 |

Material real (loops de Splice, cada pareja a su tempo, 8 compases aprendidos y medida en la vuelta siguiente):

| Pareja | Sin nada | Adaptive | Aprendido | Máximo | Golpes reconocidos |
|---|---|---|---|---|---|
| Bajo eléctrico 120 + kick deep | 0,02 (51 %) | 0,07 (54 %) | 0,10 (56 %) | 0,19 (62 %) | 38 de 38 |
| Synth bass 120 + kick gaze | 0,06 (55 %) | 0,19 (62 %) | 0,21 (61 %) | 0,36 (72 %) | 34 de 34 |
| Bajo house 128 + kick suelto | -0,01 (49 %) | 0,19 (62 %) | 0,23 (64 %) | 0,33 (70 %) | 35 de 35 |
| 808 105 + kick suelto | -0,02 (51 %) | 0,15 (59 %) | 0,20 (61 %) | 0,23 (62 %) | 35 de 35 |
| Synth bass 125 + kick suelto | -0,06 (46 %) | 0,48 (79 %) | 0,48 (79 %) | 0,47 (79 %) | 8 de 35 |

En el último, Adaptive ya llega al máximo; la huella no reconoce la mayoría de golpes (el synth no repite fase) y los deja en
directo. El peor golpe nunca queda más de 0,02 por debajo del de Adaptive.

Además: se guarda con el proyecto y vuelve al abrirlo; no va en presets ni en A/B; si después cambia la melodía no reconoce
ningún golpe (0 de 36) y queda exactamente como Adaptive (0,12 y 0,12); con Ø y con 4 ms de Delay Adaptive sigue en 0,30 y
0,31 (sin nada, 0,29).

**En Ableton Live 12 (Windows), en tiempo real** (`docs/capturas/ableton_aprender.jpg`): pista de kick sintético y pista de bajo
melódico con ataque (8 notas que se repiten cada 2 compases), 120 BPM, apeSCape en el bajo con el kick en el sidechain y
Adaptive. Con el proyecto sonando, «Aprender» (8 c.) pasó por «Aprendiendo… 12 %» y a los 16 s mostró «Aprendido: 8 c. ·
reconoce 10 de 10»; medio minuto después, «reconoce 45 de 45» (todos los golpes reproducidos usan lo aprendido). Lo que
suena no se midió dentro de Ableton (no hay forma de grabar la salida desde aquí); la mejora en fase sale del banco de pruebas.

**Límites.**
- Con un oscilador libre cada nota empieza en otra fase y sus armónicos se mueven el doble que la fundamental: lo aprendido no
  se repite. La huella lo detecta y esos golpes los decide Adaptive (no empeora, pero tampoco mejora).
- No llega al 100 %: con dos notas distintas ningún giro constante los tiene en fase todo el golpe (ver la sección 5).
- Necesita el transporte en marcha y sin saltos al grabar; con otro tempo u otra anticipación pide volver a aprender.
- La calidad (coherencia) está medida en el banco de pruebas; en Ableton se comprobó que graba, reconoce y aplica, no la medida.

## 7. Phase lock (2026-12-21): prototipo y versión en el plugin

**Por qué.** Con notas distintas en kick y bajo, su diferencia de fase gira sin parar (41 Hz contra 50 Hz: 9 vueltas por
segundo). Ningún giro constante por golpe pasa de 0,36-0,42 de media (la columna «máximo»); Adaptive y Aprender ya están
cerca de eso. Que el giro siga a esa diferencia es lo mismo que cambiar la frecuencia del bajo: estar en fase de verdad
exige que, mientras suena el kick, el subgrave del bajo suene a la frecuencia del kick.

**Qué hace.** Solo en `tests/AlignTests.cpp` (`ApeAlignTests.exe fase`):
- separa el subgrave del bajo (< 100 Hz) del resto;
- desde 20 ms antes del golpe gira el subgrave hasta la fase de arranque (como Adaptive);
- mientras el kick (en graves) no baje del 10 % de su pico, sigue su fase (en 1 ms);
- al acabar se queda con el giro que tenga, de modo que entre golpes no hay desvío de tono.

Se probaron tres maneras de leer la fase:

| Lectura de la fase | Cómo |
|---|---|
| Ideal | FFT del archivo entero |
| Con 25 ms de anticipación | Filtros simétricos de ±25 ms. Implementable: Adaptive ya añade 100 ms de latencia |
| Sin anticipación | La red de fase del plugin y filtros causales |

**Fase en graves** (250 ms tras cada golpe, +1 en fase) y **desvío de tono del subgrave** (medio / percentil 95, ponderado
por lo que suena). Datos completos en `research/measurements/phase_lock_prototipo.txt`.

| Caso | Adaptive | Máximo giro fijo | Lock con 25 ms | Desvío (25 ms) | Lock ideal | Lock sin anticipación |
|---|---|---|---|---|---|---|
| Misma nota (55 Hz) | +0,42 | 0,42 | **+0,93** (98 %) | 1,7 / 3,0 st | +0,96 | +0,69 |
| Melodía 55-41-49-65, ataque | +0,29 | 0,38 | **+0,95** (99 %) | 2,6 / 6,7 st | +0,97 | +0,71 |
| Melodía, oscilador libre | +0,32 | 0,38 | **+0,94** (98 %) | 2,7 / 7,0 st | +0,94 | +0,51 |
| Melodía a corcheas | +0,20 | 0,36 | **+0,93** (99 %) | 2,7 / 6,2 st | +0,94 | +0,56 |
| Real: bajo eléctrico 120 | +0,05 | 0,22 | +0,09 (55 %) | 0,8 / 4,8 st | +0,66 | +0,37 |
| Real: synth bass 120 | +0,18 | 0,36 | **+0,59** (84 %) | 3,0 / 9,6 st | +0,67 | +0,42 |
| Real: bajo house 128 | +0,10 | 0,34 | **+0,87** (97 %) | 2,8 / 12,7 st | +0,88 | +0,45 |
| Real: 808 105 | +0,07 | 0,42 | **+0,89** (96 %) | 2,1 / 9,5 st | +0,94 | +0,50 |
| Real: synth bass 125 | +0,06 | 0,24 | **+0,80** (92 %) | 3,6 / 14,8 st | +0,87 | +0,49 |

**Lo que se ve.**
- Con 25 ms de anticipación queda casi como el ideal: el kick y el bajo quedan en fase de verdad el 92-99 % del tiempo.
- El precio es el tono. Mientras suena el kick, el subgrave toca la nota del kick (de media 2-4 semitonos de diferencia). En
  el ataque, cuando el kick aún barre hacia arriba, llega a 6-15 semitonos. Es inevitable: es lo que significa «en fase».
- Limitar el desvío (1-6 semitonos) rompe el enganche: la fase se escapa y queda peor que Adaptive. No es un control de
  cantidad útil; habría que limitar cuándo engancha (por ejemplo, solo cuando el kick ya está cerca de la nota), no cuánto.
- Enganchar solo la parte fuerte del kick (hasta el 30 % del pico) baja el desvío a ~1,2 semitonos de media en las melodías
  sintéticas y mantiene +0,90, pero en material real a veces engancha muy poco.
- Sin anticipación (red de fase y filtros causales) la fase del kick se lee mal mientras barre: se queda en +0,5-0,7.
- Bajo eléctrico 120: con 25 ms no mejora (+0,09) aunque el ideal llega a +0,66. No está explicado: probablemente la forma
  de los golpes de ese loop de kick o la resolución de los filtros de ±25 ms en sus graves.

**En el plugin** (`src/dsp/adaptive/PhaseLock.h`, interruptor `adapt_lock` dentro de Adaptive, apagado de inicio).

Cómo funciona:
- Kick y bajo se diezman a ~3 kHz con un FIR de fase lineal.
- De ahí salen sus analíticas con FIR simétricos de ±25 ms (kick: 20-160 Hz; bajo: 20-100 Hz). El bajo que se analiza es la
  rama I de la red de fase, que es lo que suena.
- Las analíticas se interpolan de vuelta y llegan con ~27 ms de retraso, que salen de la latencia de Adaptive.
- Con Phase lock encendido, Adaptive mira al menos 80 ms por delante: análisis, más 23 ms de preparación del golpe, más hasta
  20 ms de Delay.
- La salida es lo que deja Adaptive más Re{S·(e^(iθ_lock) − e^(iθ_Adaptive))}, con S el subgrave analítico de fase cero. Así
  el resto del bajo es exactamente lo que queda.

**Primer intento, descartado.** Separar el subgrave con un paso bajo causal dejaba en el «resto» buena parte de la
fundamental (por el giro de fase del filtro), sin enganchar. Daba 0,70-0,73, igual que el prototipo sin anticipación.

**Medidas con el plugin real** (`ApeAlignTests.exe fase`; `research/measurements/phase_lock_plugin.txt`). El desvío de tono se
mide contra la salida de Adaptive, que pasa por la misma red; así se ve solo lo que añade Phase lock.

| Caso | Adaptive | Adaptive + Phase lock | Desvío que añade (medio / p95) |
|---|---|---|---|
| Misma nota (55 Hz) | +0,42 | **+0,94** (97 %) | 2,3 / 6,7 st |
| Melodía 55-41-49-65, ataque | +0,29 | **+0,95** (98 %) | 3,0 / 7,4 st |
| Melodía, oscilador libre | +0,32 | **+0,90** (97 %) | 2,9 / 7,0 st |
| Melodía a corcheas | +0,20 | **+0,89** (97 %) | 3,3 / 7,2 st |
| Real: bajo eléctrico 120 | +0,05 | **+0,48** (78 %) | 2,9 / 9,8 st |
| Real: synth bass 120 | +0,18 | **+0,54** (80 %) | 3,8 / 12,4 st |
| Real: bajo house 128 | +0,10 | **+0,87** (97 %) | 3,1 / 10,4 st |
| Real: 808 105 | +0,07 | **+0,88** (96 %) | 2,2 / 9,4 st |
| Real: synth bass 125 | +0,06 | **+0,81** (92 %) | 4,5 / 14,1 st |

Otras comprobaciones, todas correctas:
- Apagado suena bit a bit igual que Adaptive.
- Con Ø y con 4 ms de Delay: 0,95.
- A 44,1 y 96 kHz: 0,95.
- Con Anticipación 30 ms sube la latencia a 80 ms y sigue en 0,95.
- CPU: 1,54 % frente a 1,45 % de Adaptive solo (`ApeBench`).

**Es un interruptor, no una cantidad.** Con una cantidad del 50 % (seguir la mitad de la diferencia de frecuencia) la fase se
escapa igual y quedaba peor que Adaptive (hasta −0,75). Lo útil sería limitar *cuándo* engancha, no *cuánto*.

**Probado en Ableton Live 12** (tiempo real, salida grabada en pistas de audio; `research/measurements/phase_lock_ableton.txt`):
melodía con ataque 0,29 → 0,95 (98 % del tiempo en fase), lo mismo que en el banco. Apagarlo en mitad de un golpe daba un **clic**
(+23 dB de agudos en ese instante): el enganche se mezclaba con Adaptive en 2 ms y las dos salidas diferían un 68 % del pico.
Corregido: al encender o apagar, el ángulo del subgrave **gira** del de Adaptive al del enganche en 30 ms (curva suave, camino corto),
sin mezclar dos salidas. La diferencia de ángulo se sigue **de forma continua** durante el giro: recalcular el camino corto en
cada muestra (primera versión de la corrección) hacía saltar el subgrave cuando la diferencia pasaba por media vuelta en mitad del giro
(+47 dB en una de 10 conmutaciones en Ableton). La prueba `fase` conmuta 53 veces cada 173 ms, en todas las posiciones del golpe:
fundido de 2 ms +15,3 dB y camino corto +46,8 dB (las dos fallan), versión final +1,1 dB.

**Para escuchar.** Con `APE_WAV_DIR=<carpeta>` escribe, por cada caso, kick+bajo y bajo solo, con Adaptive y con Phase lock
(salida del plugin). Esta medida no dice si el desvío de tono se oye o queda tapado por el kick y el ducking: hay que escucharlo.

## 8. Límites conocidos
- Probado en Ableton Live 12 (Windows) con un solo dispositivo de audio y búfer grande; no en otros DAW ni en macOS.
- Kick y bajo distintos: el criterio es la suma en graves mientras suena el kick; cada milisegundo de retardo cuesta 0,01. Es una
  decisión de diseño (preferir no mover el bajo en el tiempo), no una medida.
- Un 808 largo que se solapa con el siguiente (sin bajar de nivel entre golpes) puede no dar ataques claros: Auto diría «no llega ningún kick».
- Deslizar el Delay cambia el tono del bajo un instante (como mucho un 4 %); invertir la polaridad pasa por cero en 4 ms.
- El control Fase no es un giro limpio en graves (ver arriba).
