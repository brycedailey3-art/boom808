cmake_minimum_required(VERSION 3.22)
project(TrapboxTest)

# Same JUCE source the plugin build uses (no re-download).
set(FETCHCONTENT_SOURCE_DIR_JUCE /home/hatch/workspace/simple-lowpass/build/_deps/juce-src)

include(FetchContent)
FetchContent_Declare(JUCE
    GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
    GIT_TAG 8.0.4
    GIT_SHALLOW ON)
FetchContent_MakeAvailable(JUCE)

# One fixed embedded 808 kit, same as the plugin.
juce_add_binary_data(TrapboxSamples
    HEADER_NAME "TrapboxSamples.h"
    NAMESPACE TrapboxSamples
    SOURCES
        ../samples/kick.wav
        ../samples/snare.wav
        ../samples/clap.wav
        ../samples/hat_closed.wav
        ../samples/hat_open.wav
        ../samples/tom.wav
        ../samples/rim.wav
        ../samples/crash.wav)

add_executable(trapbox-test harness.cpp)

target_compile_definitions(trapbox-test PRIVATE
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_VST3_CAN_REPLACE_VST2=0
    JUCE_MODAL_LOOPS_PERMITTED=1)

target_link_libraries(trapbox-test PRIVATE
    TrapboxSamples
    juce::juce_audio_utils
    juce::juce_audio_formats
    juce::juce_gui_basics
    PUBLIC
        juce::juce_recommended_config_flags
        juce::juce_recommended_warning_flags)

# Hosted proof: loads the built .vst3 through VST3PluginFormat.
add_executable(trapbox-hosted hosted.cpp)

target_compile_definitions(trapbox-hosted PRIVATE
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_VST3_CAN_REPLACE_VST2=0
    # VST3 hosting is off by default in JUCE (JUCE_PLUGINHOST_VST3
    # defaults to 0); the hosted proof needs it to load the plugin.
    JUCE_PLUGINHOST_VST3=1)

target_link_libraries(trapbox-hosted PRIVATE
    juce::juce_audio_utils
    juce::juce_audio_processors
    juce::juce_gui_extra
    PUBLIC
        juce::juce_recommended_config_flags
        juce::juce_recommended_warning_flags)
