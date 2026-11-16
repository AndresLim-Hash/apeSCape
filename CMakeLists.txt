cmake_minimum_required(VERSION 3.22)

# macOS: binario universal (Apple Silicon + Intel), desde macOS 11. Debe ir antes de project().
set(CMAKE_OSX_ARCHITECTURES "arm64;x86_64" CACHE STRING "")
set(CMAKE_OSX_DEPLOYMENT_TARGET "11.0" CACHE STRING "")

project(apeSCape VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Runtime estático en Windows: los binarios no dependen de las DLL de Visual C++.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

add_subdirectory(external/JUCE)
add_subdirectory(external/clap-juce-extensions EXCLUDE_FROM_ALL)

# --- Núcleo DSP: C++ puro, sin framework. Es lo que se conserva si algún día se cambia de framework.
add_library(apescape_dsp INTERFACE)
target_include_directories(apescape_dsp INTERFACE src)

# --- Plugin
if(APPLE)
    set(APESCAPE_FORMATS VST3 AU)
else()
    set(APESCAPE_FORMATS VST3)
endif()

juce_add_plugin(apeSCape
    COMPANY_NAME "BlackPanda"
    BUNDLE_ID com.blackpanda.apescape
    PLUGIN_MANUFACTURER_CODE Bpnd
    PLUGIN_CODE Apsc
    FORMATS ${APESCAPE_FORMATS}
    PRODUCT_NAME "apeSCape"
    IS_SYNTH FALSE
    NEEDS_MIDI_INPUT TRUE
    NEEDS_MIDI_OUTPUT FALSE
    IS_MIDI_EFFECT FALSE
    EDITOR_WANTS_KEYBOARD_FOCUS FALSE
    VST3_CATEGORIES Fx Dynamics
    AU_MAIN_TYPE kAudioUnitType_MusicEffect
    COPY_PLUGIN_AFTER_BUILD FALSE)

target_sources(apeSCape PRIVATE src/plugin/PluginProcessor.cpp)
target_compile_options(apeSCape PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/utf-8>)
target_compile_definitions(apeSCape PUBLIC
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_VST3_CAN_REPLACE_VST2=0
    JUCE_VST3_EMULATE_MIDI_CC_WITH_PARAMETERS=0   # solo usamos notas: sin 2000 parámetros de CC en la lista del DAW
    JUCE_DISPLAY_SPLASH_SCREEN=0)

target_link_libraries(apeSCape
    PRIVATE
        apescape_dsp
        juce::juce_audio_utils
    PUBLIC
        juce::juce_recommended_config_flags
        juce::juce_recommended_lto_flags
        juce::juce_recommended_warning_flags)

# CLAP mediante el adaptador de la comunidad (JUCE 9.0.4 no trae CLAP propio).
clap_juce_extensions_plugin(TARGET apeSCape
    CLAP_ID "com.blackpanda.apescape"
    CLAP_FEATURES audio-effect compressor stereo mono)

# --- Pruebas del núcleo DSP (sin framework)
enable_testing()
add_executable(ApeDspTests tests/DspTests.cpp)
target_link_libraries(ApeDspTests PRIVATE apescape_dsp)
target_compile_options(ApeDspTests PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/utf-8 /W4>)
add_test(NAME dsp COMMAND ApeDspTests)

add_executable(ApeAdvancedTests tests/AdvancedTests.cpp)
target_link_libraries(ApeAdvancedTests PRIVATE apescape_dsp)
target_compile_options(ApeAdvancedTests PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/utf-8 /W4>)
add_test(NAME advanced COMMAND ApeAdvancedTests)

add_executable(ApeOutputTests tests/OutputTests.cpp)
target_link_libraries(ApeOutputTests PRIVATE apescape_dsp)
target_compile_options(ApeOutputTests PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/utf-8 /W4>)
add_test(NAME output COMMAND ApeOutputTests)

option(APESCAPE_BUILD_TOOLS "Herramientas de medida (host de prueba)" ON)
if(APESCAPE_BUILD_TOOLS)
    add_subdirectory(tools/refprobe)
endif()
