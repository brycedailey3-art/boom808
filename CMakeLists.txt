cmake_minimum_required(VERSION 3.22)
project(Boom808 VERSION 7.0.0)

include(FetchContent)
FetchContent_Declare(JUCE
    GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
    GIT_TAG 8.0.4
    GIT_SHALLOW ON)
FetchContent_MakeAvailable(JUCE)

juce_add_plugin(Boom808
    COMPANY_NAME "j5002"
    PLUGIN_MANUFACTURER_CODE j500
    PLUGIN_CODE Bm80
    FORMATS VST3
    PRODUCT_NAME "Boom808 v7"
    IS_SYNTH TRUE
    NEEDS_MIDI_INPUT TRUE
    NEEDS_MIDI_OUTPUT FALSE)

target_sources(Boom808 PRIVATE Boom808.cpp)

# One fixed embedded 808 kit (no switching in v3). WAVs are compiled into
# the plugin binary, so the Windows VST3 works standalone.
juce_add_binary_data(Boom808Samples
    HEADER_NAME "Boom808Samples.h"
    NAMESPACE Boom808Samples
    SOURCES
        samples/kick.wav
        samples/snare.wav
        samples/clap.wav
        samples/hat_closed.wav
        samples/hat_open.wav
        samples/tom.wav
        samples/rim.wav
        samples/crash.wav)

target_compile_definitions(Boom808 PUBLIC
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_VST3_CAN_REPLACE_VST2=0)

target_link_libraries(Boom808
    PRIVATE
        Boom808Samples
        juce::juce_audio_utils
        juce::juce_audio_formats
        juce::juce_dsp
    PUBLIC
        juce::juce_recommended_config_flags
        juce::juce_recommended_warning_flags)
