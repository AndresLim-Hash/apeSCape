# Fase 10 · Compatibilidad

Estado a 2026-11-16. Windows, VST3 y CLAP. macOS (y AU) sigue aplazado por decisión del usuario.

## Qué se ha hecho

1. **Batería de compatibilidad propia** (`tests/HostTests.cpp`, 122 comprobaciones): el plugin real, con su ventana, sometido a
   lo que hacen los DAW y los validadores.
2. **Las mismas pruebas con AddressSanitizer** (`build_asan.bat`): busca accesos a memoria fuera de límites o ya liberada.
3. **Reaper 7.86 con audio real** (`tools/reaper/host_check.lua`): carga, ventana, latencia declarada, render y copia de estado,
   en VST3 y en CLAP.
4. Tres correcciones en el plugin y una protección nueva (abajo).

## Correcciones

| Problema | Cómo se vio | Arreglo |
|---|---|---|
| El bypass del DAW no compensaba la latencia: al puentear el plugin, la pista se adelantaba hasta 105 ms | revisión del código; después, prueba | `processBlockBypassed` retrasa la entrada lo mismo que declara el plugin, también si arranca ya en bypass |
| El aviso de cambio de latencia salía del hilo de audio | revisión del código | lo declara un temporizador en el hilo de mensajes; el audio solo anota el valor |
| Cargar un proyecto marcaba un parámetro (Auto) como modificado | revisión del código | Auto se pone a cero dentro del estado antes de cargarlo, sin avisar al DAW |
| Con tempo 0, negativo o no numérico, un ciclo disparado (Audio o MIDI) se quedaba parado en el fondo de la forma: silencio | prueba nueva | se conserva el último tempo válido (120 al empezar) |

## Batería de compatibilidad (todo pasa)

| Grupo | Qué comprueba |
|---|---|
| Buses | entrada mono o estéreo con sidechain ausente, mono o estéreo; rechaza estéreo→mono y 5.1 |
| Frecuencias y bloques | 8, 22,05, 44,1, 48, 88,2, 96 y 192 kHz con bloques de 1, 16, 63, 441, 512, 2048 y 8192 muestras (los dos últimos, mayores que el anunciado, como hace FL Studio); bloque de 0 muestras; preparar y liberar dos veces |
| Troceo | mismo sonido con bloques de 64, 480 y al azar, en Sync y Audio y con cada interacción: diferencia nula |
| Latencia | la declarada coincide muestra a muestra con la medida, en 6 configuraciones, a 44,1 y 96 kHz, recién preparado y en marcha, **y también en bypass** |
| Estado | 10 estados al azar: otra instancia los carga con los 72 parámetros iguales y suena idéntica muestra a muestra; datos corruptos, vacíos o truncados no rompen nada; Auto nunca se carga pulsado |
| Parámetros al azar | 1500 bloques con los 72 parámetros cambiando en cada bloque, notas MIDI y saltos de posición: salida finita y **ninguna reserva de memoria (`new`) en el hilo de audio** |
| Transporte | sin información, parado, arrancando y parando, tempo 0 / negativo / 999 / cambiante, bucle, posición negativa, posición muy lejana, retroceso en cada bloque |
| Silencio | sin denormales (144 µs por bloque en silencio frente a 174 µs con señal) y salida en cero exacto |
| Ventana | 12 aperturas y cierres con el audio en otro hilo, parámetros al azar y cargas de estado |
| Instancias | 16 a la vez en 16 hilos, independientes |

AddressSanitizer: las cuatro baterías (núcleo, avanzado, salida y compatibilidad) pasan sin ningún error de memoria.

## Reaper 7.86 (Windows)

| Comprobación | VST3 | CLAP |
|---|---|---|
| Carga, 4 entradas (principal + sidechain) y 2 salidas | sí | sí |
| La ventana se abre dentro del DAW | sí (captura revisada) | sí (captura revisada) |
| Latencia declarada en Audio + Adaptive | 4631 muestras a 44,1 kHz (105 ms) | 4631 |
| Vuelve a 0 al pasar a Sync | sí | sí |
| Render solo con la señal seca, comparado con el render sin plugin | idéntico (−138 dB, redondeo de 24 bits) | idéntico |
| Render con ducking: VST3 frente a CLAP | idénticos, muestra a muestra | |
| Copiar el efecto a otra pista (guardar y cargar estado en el DAW) | 0 parámetros distintos | 0 |

### Limitación encontrada: CLAP en Reaper con el audio cerrado

Reaper cierra el dispositivo de audio cuando pierde el foco (preferencia activada de fábrica). Si en ese estado se cambia un
ajuste que modifica la latencia (pasar a modo Audio, activar Adaptive, el limitador o el sobremuestreo) y se renderiza a
continuación, el **primer** render del CLAP empieza con la compensación antigua: el ducking sale unos 104 ms tarde y se
corrige solo a mitad del render. El segundo render ya es correcto. Se reproduce siempre con `reaper.Audio_Quit()` (4 de 4) y
nunca en VST3 (0 de 4), ni en CLAP si el audio está abierto (0 de más de 200 renders) o si la latencia ya estaba asentada.

Causa, hasta donde se ha podido ver con la traza: el CLAP solo puede cambiar de latencia reiniciándose, Reaper aplaza ese
reinicio hasta que empieza el render y arranca con el valor anterior. El adaptador de CLAP sigue la norma; no hay arreglo
limpio desde el plugin. En Reaper se recomienda el VST3. Ableton no usa CLAP.

**Sin explicar:** durante la investigación, dos renders del CLAP salieron completamente mudos (uno de ellos sin cambio de
latencia reciente). No se ha vuelto a ver en más de 200 renders ni se ha podido provocar. La traza no mostró muestras no
finitas ni dos hilos procesando a la vez. Queda anotado como riesgo abierto del CLAP en Reaper.

## Diagnóstico que queda en el plugin

- `Engine::nonFiniteCount()`: muestras que la protección de salida ha tenido que poner a cero. Debe ser siempre 0.
- Variable de entorno `APESCAPE_TRACE` (cualquier valor, antes de abrir el DAW): el plugin escribe en
  `%TEMP%\apescape_trace.txt` cada preparación y liberación, los primeros bloques, cambios de hilo, tempo o tamaño de bloque,
  y avisa si dos hilos procesan a la vez o si se prepara mientras se procesa. Sin la variable no hace nada.

## Sin hacer o sin probar

1. **Validadores externos** (pluginval y clap-validator): descargados en `tools/validadores` pero **no ejecutados**; el
   sistema de permisos bloqueó la ejecución de binarios descargados y falta el visto bueno del usuario. El validador de
   Steinberg sí se pasó después, a petición del usuario: 537 de 537 (ver `docs/09-presets-fabrica.md`).
2. **Ableton, FL Studio, Studio One y Pro Tools**: sin probar. Solo Reaper. (Pro Tools necesita AAX, que no está previsto.)
3. La copia instalada en `Common Files` es la de la Fase 9: no lleva estas correcciones hasta que se reinstale.
4. Automatización dibujada en el DAW, guardado y reapertura de un proyecto completo, y cambio de tamaño de la ventana dentro
   del DAW: sin probar (el estado se ha probado copiando el efecto entre pistas).
5. El contador de reservas de memoria solo ve `new`, no `malloc` directo.
6. macOS, AU y procesadores AMD: sin probar.
