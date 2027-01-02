cmake_minimum_required(VERSION 3.22)

# Version = 1.1.N. N es el numero de cambios guardados en git: sube solo con cada actualizacion.
# Para un salto grande, cambia el 1.1 de aqui abajo.
set(LOBO_VERSION_BASE "1.1")
set(LOBO_BUILD 0)
execute_process(COMMAND git rev-list --count HEAD
                WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
                OUTPUT_VARIABLE LOBO_COUNT OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
if(LOBO_COUNT MATCHES "^[0-9]+$")
    set(LOBO_BUILD ${LOBO_COUNT})
endif()
project(LoboEQ4 VERSION ${LOBO_VERSION_BASE}.${LOBO_BUILD})
message(STATUS "LOBO EQ+ version ${PROJECT_VERSION}")

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

include(FetchContent)
FetchContent_Declare(
    JUCE
    GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
    GIT_TAG 8.0.4
)
FetchContent_MakeAvailable(JUCE)

juce_add_plugin(LoboEQ4
    COMPANY_NAME "LoboAudio"
    IS_SYNTH FALSE
    NEEDS_MIDI_INPUT FALSE
    NEEDS_MIDI_OUTPUT FALSE
    IS_MIDI_EFFECT FALSE
    EDITOR_WANTS_KEYBOARD_FOCUS FALSE
    COPY_PLUGIN_AFTER_BUILD FALSE
    # Estos dos codigos son la identidad del plugin para el DAW: no cambiarlos o se pierden los proyectos guardados
    PLUGIN_MANUFACTURER_CODE Lobo
    PLUGIN_CODE Leq4
    FORMATS VST3 Standalone
    PRODUCT_NAME "LOBO EQ+"
)

target_sources(LoboEQ4
    PRIVATE
        Source/PluginProcessor.cpp
        Source/PluginProcessor.h
        Source/PluginEditor.cpp
        Source/PluginEditor.h
        Source/LoboLook.cpp
        Source/LoboLook.h
)

# Letra del plugin (Inter, licencia libre en Fonts/LICENSE-Inter.txt)
juce_add_binary_data(LoboFonts SOURCES
    Fonts/Inter-Regular.ttf
    Fonts/Inter-Medium.ttf
    Fonts/Inter-SemiBold.ttf
)

target_compile_definitions(LoboEQ4
    PUBLIC
        JUCE_WEB_BROWSER=0
        JUCE_USE_CURL=0
        JUCE_VST3_CAN_REPLACE_VST2=0
)

target_link_libraries(LoboEQ4
    PRIVATE
        LoboFonts
        juce::juce_audio_utils
        juce::juce_dsp
    PUBLIC
        juce::juce_recommended_config_flags
        juce::juce_recommended_lto_flags
        juce::juce_recommended_warning_flags
)