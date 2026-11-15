# Host de medida: carga un .vst3 por la interfaz VST3, como un DAW.
juce_add_console_app(RefProbe PRODUCT_NAME "RefProbe")

target_sources(RefProbe PRIVATE RefProbe.cpp)
target_compile_options(RefProbe PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/utf-8>)
target_compile_definitions(RefProbe PRIVATE
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_PLUGINHOST_VST3=1
    JUCE_MODAL_LOOPS_PERMITTED=1)

target_link_libraries(RefProbe
    PRIVATE
        juce::juce_audio_processors
    PUBLIC
        juce::juce_recommended_config_flags
        juce::juce_recommended_warning_flags)
