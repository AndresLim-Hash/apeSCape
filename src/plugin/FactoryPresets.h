// Presets de fábrica. Van dentro del plugin (no dependen de archivos instalados) y son propios de apeSCape:
// cada uno parte de los valores por defecto y solo indica lo que cambia.
// Divisiones: 0 = 2/1, 1 = 1/1, 2 = 1/2, 3 = 1/2 P, 4 = 1/2 T, 5 = 1/4, 6 = 1/4 P, 7 = 1/4 T, 8 = 1/8, 9 = 1/8 P, 10 = 1/8 T,
//             11 = 1/16, 12 = 1/16 P, 13 = 1/16 T, 14 = 1/32.
// Formas: 0 Clásica, 1 Ceñida, 2 Suelta, 3 Larga, 4 Muro, 5 Golpe, 6 Suave, 7 Doble, 8 Corte de cola, 9 Fundido, 10 Oleada,
//         11 Puerta, 12 Personalizada.
// Con True Multiband: etapa 1 = graves, etapa 2 = medios, etapa 3 = agudos, etapa 4 = todo.
#pragma once

#include <utility>
#include <vector>

struct FactoryPreset
{
    const char* category;
    const char* name;
    std::vector<std::pair<const char*, float>> values;
    std::vector<std::pair<int, const char*>> shapes;      // etapa (0..3) y forma personalizada "x,y,curva;…"
};

inline const std::vector<FactoryPreset>& factoryPresets()
{
    static const std::vector<FactoryPreset> presets = {
        // --- Bombeo al tempo (Sync, sin latencia)
        { "Bombeo", "Negras clásico", {}, {} },
        { "Bombeo", "Negras ceñido", { { "s1_shape", 1 } }, {} },
        { "Bombeo", "Negras suelto", { { "s1_shape", 2 } }, {} },
        { "Bombeo", "House largo", { { "s1_shape", 3 }, { "s1_mix", 85 } }, {} },
        { "Bombeo", "Pop discreto", { { "s1_shape", 6 }, { "s1_mix", 45 } }, {} },
        { "Bombeo", "Solo el golpe", { { "s1_shape", 5 } }, {} },
        { "Bombeo", "Muro de trance", { { "s1_shape", 4 } }, {} },
        { "Bombeo", "Corcheas", { { "s1_shape", 1 }, { "s1_rate", 8 } }, {} },
        { "Bombeo", "Tresillos de negra", { { "s1_shape", 1 }, { "s1_rate", 7 } }, {} },
        { "Bombeo", "A contratiempo", { { "s1_shape", 1 }, { "s1_pos", 0.5f } }, {} },
        // Tres golpes por compás en las corcheas 1, 4 y 7 (3 + 3 + 2), dibujados en una sola forma de un compás.
        { "Bombeo", "Tresillo latino (3 + 3 + 2)", { { "s1_shape", 12 }, { "s1_rate", 1 } },
          { { 0, "0,1,0;0.004,0,0;0.025,0,0.35;0.12,1,0;0.375,1,0;0.379,0,0;0.4,0,0.35;0.495,1,0;0.75,1,0;0.754,0,0;0.775,0,0.35;0.87,1,0;1,1,0" } } },

        // --- Varias etapas a la vez
        { "Multietapa", "Golpe y cola", { { "s1_shape", 5 }, { "s2_on", 1 }, { "s2_mix", 35 }, { "s2_shape", 3 } }, {} },
        { "Multietapa", "Respira cada compás", { { "s2_on", 1 }, { "s2_mix", 40 }, { "s2_shape", 8 }, { "s2_rate", 1 } }, {} },
        { "Multietapa", "Tres contra cuatro", { { "s2_on", 1 }, { "s2_mix", 50 }, { "s2_shape", 1 }, { "s2_rate", 6 } }, {} },
        { "Multietapa", "Semicorcheas vivas", { { "s2_on", 1 }, { "s2_mix", 30 }, { "s2_shape", 5 }, { "s2_rate", 11 } }, {} },
        { "Multietapa", "Ola de compás", { { "s2_on", 1 }, { "s2_mix", 50 }, { "s2_shape", 10 }, { "s2_rate", 1 } }, {} },
        { "Multietapa", "Negras con fantasma", { { "s2_on", 1 }, { "s2_mix", 40 }, { "s2_shape", 5 }, { "s2_pos", 0.5f } }, {} },
        { "Multietapa", "Movimiento completo", { { "s2_on", 1 }, { "s2_mix", 40 }, { "s2_shape", 5 }, { "s2_rate", 8 }, { "s2_pos", 0.5f },
                                                 { "s3_on", 1 }, { "s3_mix", 30 }, { "s3_shape", 6 }, { "s3_rate", 2 },
                                                 { "s4_on", 1 }, { "s4_mix", 25 }, { "s4_shape", 10 }, { "s4_rate", 0 } }, {} },

        // --- Siguiendo al kick de verdad (modo Audio; necesita el kick en el sidechain)
        { "Kick real", "Sigue al kick", { { "trigger_mode", 2 } }, {} },
        { "Kick real", "Sigue al kick, ceñido", { { "trigger_mode", 2 }, { "s1_shape", 1 }, { "det_sens", 60 } }, {} },
        { "Kick real", "Kick y bajo en fase (Adaptive)", { { "trigger_mode", 2 }, { "interaction", 1 } }, {} },
        { "Kick real", "Solo donde suena el kick (Spectra)", { { "trigger_mode", 2 }, { "interaction", 2 }, { "s1_shape", 5 }, { "s1_mix", 30 },
                                                               { "spec_amount", 70 } }, {} },
        { "Kick real", "Redobles y kicks rápidos", { { "trigger_mode", 2 }, { "det_algo", 2 }, { "det_minint", 15 }, { "s1_shape", 5 }, { "s1_rate", 8 } }, {} },
        { "Kick real", "Kick con capas encima", { { "trigger_mode", 2 }, { "det_algo", 1 }, { "det_group", 35 } }, {} },
        { "Kick real", "Más fuerte, más hondo", { { "trigger_mode", 2 }, { "det_dyn", 60 } }, {} },
        { "Kick real", "Sin latencia", { { "trigger_mode", 2 }, { "det_look", 0 }, { "s1_shape", 1 } }, {} },
        { "Kick real", "RingMod suave", { { "interaction", 3 }, { "ring_amount", 60 }, { "ring_smooth", 40 }, { "s1_mix", 50 } }, {} },
        { "Kick real", "RingMod de anillo", { { "interaction", 3 }, { "ring_type", 1 }, { "ring_amount", 45 }, { "s1_on", 0 } }, {} },

        // --- Disparado por notas
        { "MIDI", "Una nota, un bombeo", { { "trigger_mode", 1 } }, {} },
        { "MIDI", "Abajo mientras dure la nota", { { "trigger_mode", 1 }, { "midi_hold", 1 }, { "s1_shape", 4 } }, {} },
        { "MIDI", "Según la fuerza de la nota", { { "trigger_mode", 1 }, { "midi_vel", 70 } }, {} },
        { "MIDI", "Notas cortas, golpe corto", { { "trigger_mode", 1 }, { "s1_shape", 5 }, { "s1_rate", 8 } }, {} },

        // --- True Multiband
        { "Multibanda", "Solo los graves", { { "mb_on", 1 }, { "mb_low", 120 }, { "mb_high", 800 } }, {} },
        { "Multibanda", "Graves a fondo, medios suaves", { { "mb_on", 1 }, { "mb_low", 100 }, { "mb_high", 600 }, { "s2_on", 1 }, { "s2_mix", 40 }, { "s2_shape", 1 },
                                                           { "s3_on", 1 }, { "s3_mix", 15 }, { "s3_shape", 5 } }, {} },
        { "Multibanda", "Hueco para el sub", { { "mb_on", 1 }, { "mb_low", 80 }, { "mb_high", 300 }, { "s1_shape", 4 }, { "s2_on", 1 }, { "s2_mix", 30 },
                                               { "s2_shape", 6 } }, {} },
        { "Multibanda", "Brillo que respira", { { "mb_on", 1 }, { "mb_low", 150 }, { "mb_high", 2500 }, { "s3_on", 1 }, { "s3_mix", 60 }, { "s3_shape", 3 } }, {} },
        { "Multibanda", "Medios al ritmo, graves quietos", { { "mb_on", 1 }, { "mb_low", 150 }, { "mb_high", 3000 }, { "s1_on", 0 }, { "s2_on", 1 }, { "s2_mix", 80 },
                                                             { "s2_shape", 1 }, { "s2_rate", 8 } }, {} },
        { "Multibanda", "Kick real por bandas", { { "trigger_mode", 2 }, { "mb_on", 1 }, { "mb_low", 110 }, { "mb_high", 700 }, { "s2_on", 1 }, { "s2_mix", 35 },
                                                  { "s2_shape", 1 } }, {} },
        { "Multibanda", "Corte limpio a 48 dB", { { "mb_on", 1 }, { "mb_slope", 3 }, { "mb_low", 100 }, { "mb_high", 500 } }, {} },

        // --- Estéreo y salida
        { "Estéreo y salida", "Graves en mono", { { "mono_on", 1 }, { "mono_hz", 120 } }, {} },
        { "Estéreo y salida", "Bombeo solo en el centro", { { "duck_target", 1 } }, {} },
        { "Estéreo y salida", "Bombeo solo en los lados", { { "duck_target", 2 }, { "width", 120 } }, {} },
        { "Estéreo y salida", "En paralelo al 50 %", { { "mix", 50 } }, {} },
        { "Estéreo y salida", "Con limitador de seguridad", { { "ceil_mode", 1 }, { "ceil_level", -0.3f } }, {} },
        { "Estéreo y salida", "Con clip suave", { { "ceil_mode", 2 }, { "ceil_level", -0.5f }, { "ceil_os", 1 } }, {} },

        // --- Efectos rítmicos
        { "Creativos", "Puerta en corcheas", { { "s1_shape", 11 }, { "s1_rate", 8 } }, {} },
        { "Creativos", "Trance gate en semicorcheas", { { "s1_shape", 11 }, { "s1_rate", 11 }, { "s1_mix", 90 } }, {} },
        { "Creativos", "Tartamudeo en tresillos", { { "s1_shape", 11 }, { "s1_rate", 10 } }, {} },
        { "Creativos", "Doble golpe", { { "s1_shape", 7 } }, {} },
        { "Creativos", "Oleada de compás", { { "s1_shape", 10 }, { "s1_rate", 1 } }, {} },
        { "Creativos", "Se apaga cada dos compases", { { "s1_shape", 9 }, { "s1_rate", 0 } }, {} },
        { "Creativos", "Escalera de cuatro pasos", { { "s1_shape", 12 }, { "s1_rate", 1 } },
          { { 0, "0,0,0;0.24,0,0;0.25,0.33,0;0.49,0.33,0;0.5,0.66,0;0.74,0.66,0;0.75,1,0;1,1,0" } } },
        { "Creativos", "Diente de sierra", { { "s1_shape", 12 }, { "s1_rate", 8 } },
          { { 0, "0,1,0;0.004,0,0;1,1,0" } } },
    };
    return presets;
}
