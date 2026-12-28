cmake_minimum_required(VERSION 3.22)

# macOS: binario universal (Apple Silicon + Intel), desde macOS 11. Debe ir antes de project().
set(CMAKE_OSX_ARCHITECTURES "arm64;x86_64" CACHE STRING "")
set(CMAKE_OSX_DEPLOYMENT_TARGET "11.0" CACHE STRING "")

project(apeSCape VERSION 0.10.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Runtime estático en Windows: los binarios no dependen de las DLL de Visual C++.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

# Diagnóstico: -DAPESCAPE_ASAN=ON compila todo con AddressSanitizer (accesos fuera de límites, memoria liberada).
# Usar en una carpeta de compilación aparte; ver build_asan.bat.
option(APESCAPE_ASAN "Compilar con AddressSanitizer" OFF)
if(APESCAPE_ASAN AND MSVC)
    add_compile_options(/fsanitize=address /Zi /Oy-)
    add_link_options(/DEBUG /INCREMENTAL:NO)
endif()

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
    COMPANY_NAME "Blackpanda"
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

set(APESCAPE_PLUGIN_SOURCES src/plugin/PluginProcessor.cpp src/link/MasterLink.cpp src/ui/PluginEditor.cpp src/ui/EditorHelp.cpp)
target_sources(apeSCape PRIVATE ${APESCAPE_PLUGIN_SOURCES})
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
        juce::juce_dsp
    PUBLIC
        juce::juce_recommended_config_flags
        juce::juce_recommended_lto_flags
        juce::juce_recommended_warning_flags)

# Renderiza la ventana a PNG sin DAW, para revisar la interfaz.
juce_add_console_app(ApeUiSnapshot PRODUCT_NAME "ApeUiSnapshot")
target_sources(ApeUiSnapshot PRIVATE tests/UiSnapshot.cpp ${APESCAPE_PLUGIN_SOURCES})
target_compile_options(ApeUiSnapshot PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/utf-8>)
target_compile_definitions(ApeUiSnapshot PRIVATE MASTERLINK_FIRST_PORT=47900 JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_MODAL_LOOPS_PERMITTED=1
    JucePlugin_Name="apeSCape" JucePlugin_VersionString="${PROJECT_VERSION}")
target_link_libraries(ApeUiSnapshot
    PRIVATE
        apescape_dsp
        juce::juce_audio_utils
        juce::juce_dsp
    PUBLIC
        juce::juce_recommended_config_flags
        juce::juce_recommended_warning_flags)

# Pruebas de compatibilidad: el plugin real sometido a lo que hacen los DAW y los validadores.
juce_add_console_app(ApeHostTests PRODUCT_NAME "ApeHostTests")
target_sources(ApeHostTests PRIVATE tests/HostTests.cpp ${APESCAPE_PLUGIN_SOURCES})
target_compile_options(ApeHostTests PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/utf-8>)
target_compile_definitions(ApeHostTests PRIVATE MASTERLINK_FIRST_PORT=47900 JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_MODAL_LOOPS_PERMITTED=1
    JucePlugin_Name="apeSCape" JucePlugin_VersionString="${PROJECT_VERSION}")
target_link_libraries(ApeHostTests
    PRIVATE
        apescape_dsp
        juce::juce_audio_utils
        juce::juce_dsp
    PUBLIC
        juce::juce_recommended_config_flags
        juce::juce_recommended_warning_flags)

# Detección de fase y Auto (Alineación): el plugin real, con medidas independientes del resultado.
juce_add_console_app(ApeAlignTests PRODUCT_NAME "ApeAlignTests")
target_sources(ApeAlignTests PRIVATE tests/AlignTests.cpp ${APESCAPE_PLUGIN_SOURCES})
target_compile_options(ApeAlignTests PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/utf-8>)
target_compile_definitions(ApeAlignTests PRIVATE MASTERLINK_FIRST_PORT=47900 JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_MODAL_LOOPS_PERMITTED=1
    JucePlugin_Name="apeSCape" JucePlugin_VersionString="${PROJECT_VERSION}")
target_link_libraries(ApeAlignTests
    PRIVATE
        apescape_dsp
        juce::juce_audio_utils
        juce::juce_dsp
    PUBLIC
        juce::juce_recommended_config_flags
        juce::juce_recommended_warning_flags)

# Banco de rendimiento: CPU por configuración, instancias y ventana.
juce_add_console_app(ApeBench PRODUCT_NAME "ApeBench")
target_sources(ApeBench PRIVATE tests/Bench.cpp ${APESCAPE_PLUGIN_SOURCES})
target_compile_options(ApeBench PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/utf-8>)
target_compile_definitions(ApeBench PRIVATE MASTERLINK_FIRST_PORT=47900 JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_MODAL_LOOPS_PERMITTED=1 NOMINMAX
    JucePlugin_Name="apeSCape" JucePlugin_VersionString="${PROJECT_VERSION}")
target_link_libraries(ApeBench
    PRIVATE
        apescape_dsp
        juce::juce_audio_utils
        juce::juce_dsp
    PUBLIC
        juce::juce_recommended_config_flags
        juce::juce_recommended_warning_flags)

# CLAP mediante el adaptador de la comunidad (JUCE 9.0.4 no trae CLAP propio).
clap_juce_extensions_plugin(TARGET apeSCape
    CLAP_ID "com.blackpanda.apescape"
    CLAP_FEATURES audio-effect compressor stereo mono)

# --- Instalador propio de Windows: un .exe con el VST3, el CLAP y el manual dentro. Queda en dist/.
if(WIN32)
    set(APE_ARTEFACTS "${CMAKE_BINARY_DIR}/apeSCape_artefacts/${CMAKE_BUILD_TYPE}")
    set(APE_PAYLOAD_VST3 "${APE_ARTEFACTS}/VST3/apeSCape.vst3/Contents/x86_64-win/apeSCape.vst3")
    set(APE_PAYLOAD_MODULEINFO "${APE_ARTEFACTS}/VST3/apeSCape.vst3/Contents/Resources/moduleinfo.json")
    set(APE_PAYLOAD_CLAP "${APE_ARTEFACTS}/CLAP/apeSCape.clap")
    set(APE_PAYLOAD_MANUAL "${CMAKE_SOURCE_DIR}/docs/manual/Manual-apeSCape.pdf")
    set(APE_PAYLOAD_MASTERLINK "${CMAKE_SOURCE_DIR}/tools/installer/master_link")
    configure_file(tools/installer/payload.rc.in "${CMAKE_BINARY_DIR}/installer/payload.rc" @ONLY)

    add_executable(ApeInstaller WIN32 tools/installer/Installer.cpp "${CMAKE_BINARY_DIR}/installer/payload.rc")
    set_source_files_properties("${CMAKE_BINARY_DIR}/installer/payload.rc" PROPERTIES
        OBJECT_DEPENDS "${APE_PAYLOAD_VST3};${APE_PAYLOAD_MODULEINFO};${APE_PAYLOAD_CLAP};${APE_PAYLOAD_MANUAL};${APE_PAYLOAD_MASTERLINK}/MASTER LINK.amxd;${APE_PAYLOAD_MASTERLINK}/LEEME.txt;${APE_PAYLOAD_MASTERLINK}/fecha.txt")
    target_include_directories(ApeInstaller PRIVATE tools/installer)
    target_compile_definitions(ApeInstaller PRIVATE UNICODE _UNICODE NOMINMAX APE_VERSION_W=L"${PROJECT_VERSION}")
    target_compile_options(ApeInstaller PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/utf-8 /W4>)
    add_dependencies(ApeInstaller apeSCape_VST3 apeSCape_CLAP)
    set_target_properties(ApeInstaller PROPERTIES
        OUTPUT_NAME "apeSCape-Setup-${PROJECT_VERSION}"
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_SOURCE_DIR}/dist")
endif()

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
