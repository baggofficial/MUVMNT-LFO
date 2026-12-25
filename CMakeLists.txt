cmake_minimum_required(VERSION 3.22)
project(FreeLfoTool VERSION 0.1.13)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

include(FetchContent)
FetchContent_Declare(JUCE
    GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
    GIT_TAG 8.0.6
    GIT_SHALLOW ON)
FetchContent_MakeAvailable(JUCE)

# JUCE 8.0.6 crashes if a VST3 host supports right-click parameter menus but returns no menu for a request
# (https://github.com/juce-framework/JUCE/issues/1788). Add the missing check to the fetched copy before it is compiled.
set(vst3_client "${juce_SOURCE_DIR}/modules/juce_audio_plugin_client/juce_audio_plugin_client_VST3.cpp")
file(READ "${vst3_client}" vst3_code)
if(NOT vst3_code MATCHES "FreeLfo: no menu")
    set(unchecked "return std::make_unique<EditorContextMenu> (editor, menu);")
    string(FIND "${vst3_code}" "${unchecked}" unchecked_at)
    if(unchecked_at EQUAL -1)
        message(FATAL_ERROR "JUCE's VST3 context menu code has changed: check whether the null-menu patch in CMakeLists.txt is still needed")
    endif()
    string(REPLACE "${unchecked}" "if (menu == nullptr) return {}; // FreeLfo: no menu from the host\n\n            ${unchecked}" vst3_code "${vst3_code}")
    file(WRITE "${vst3_client}" "${vst3_code}")
endif()

juce_add_plugin(FreeLfoTool
    COMPANY_NAME "MUVMNT"
    PRODUCT_NAME "MUVMNT LFO"
    # Hosts know the plugin by these two codes, not by its name. Keep them, or saved DAW projects lose the plugin.
    PLUGIN_MANUFACTURER_CODE Frlf
    PLUGIN_CODE Flt1
    FORMATS VST3 Standalone
    IS_SYNTH FALSE
    NEEDS_MIDI_INPUT TRUE
    NEEDS_MIDI_OUTPUT FALSE
    COPY_PLUGIN_AFTER_BUILD FALSE)

# Bundled UI fonts (Inter, IBM Plex Sans Condensed and IBM Plex Mono, all SIL Open Font License; see the license files in Assets/Fonts)
juce_add_binary_data(FreeLfoFonts HEADER_NAME "FreeLfoFontData.h" NAMESPACE FreeLfoFontData
    SOURCES Assets/Fonts/Inter-Regular.ttf Assets/Fonts/Inter-SemiBold.ttf
            Assets/Fonts/IBMPlexMono-Regular.ttf Assets/Fonts/IBMPlexMono-SemiBold.ttf
            Assets/Fonts/IBMPlexSansCondensed-Regular.ttf Assets/Fonts/IBMPlexSansCondensed-SemiBold.ttf)
set_target_properties(FreeLfoFonts PROPERTIES POSITION_INDEPENDENT_CODE ON)

set(FREELFO_SOURCES
    Source/PluginProcessor.cpp
    Source/ProcessorParameters.cpp
    Source/ProcessorState.cpp
    Source/ProcessorRecording.cpp
    Source/ProcessorTrigger.cpp
    Source/ProcessorAlign.cpp
    Source/ProcessorRender.cpp
    Source/PluginEditor.cpp
    Source/EnvelopeEditor.cpp
    Source/MultibandPanel.cpp
    Source/PresetMenu.cpp)
target_sources(FreeLfoTool PRIVATE ${FREELFO_SOURCES})

target_compile_definitions(FreeLfoTool PUBLIC
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_VST3_CAN_REPLACE_VST2=0)

target_link_libraries(FreeLfoTool
    PRIVATE FreeLfoFonts juce::juce_audio_utils
    PUBLIC
        juce::juce_recommended_config_flags
        juce::juce_recommended_lto_flags
        juce::juce_recommended_warning_flags)

# The test programs and the CPU benchmark (not built by default):  cmake -B build -DFREELFO_BENCH=ON
option(FREELFO_BENCH "Build the test programs and the CPU benchmark" OFF)
if(FREELFO_BENCH)
    # Each one is its own main() plus the whole plugin. Extra arguments are added to the compile definitions.
    function(freelfo_test_app name main_file)
        juce_add_console_app(${name} PRODUCT_NAME "${name}")
        target_sources(${name} PRIVATE ${main_file} ${FREELFO_SOURCES})
        target_link_libraries(${name} PRIVATE
            FreeLfoFonts
            juce::juce_audio_utils
            juce::juce_recommended_config_flags
            juce::juce_recommended_lto_flags)
        target_compile_definitions(${name} PRIVATE JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 ${ARGN})
    endfunction()

    freelfo_test_app(LfoBench tests/bench.cpp)
    freelfo_test_app(LfoAudioTest tests/audio_test.cpp)
    freelfo_test_app(LfoMonkey tests/monkey.cpp JUCE_MODAL_LOOPS_PERMITTED=1)
    freelfo_test_app(LfoSnap tests/snapshot.cpp JUCE_MODAL_LOOPS_PERMITTED=1)
endif()
