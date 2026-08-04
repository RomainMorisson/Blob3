# =============================================================================
# Gibson Visualizer — 2 plugins : Sender (analyse) + Receiver (visualiseur 3D)
#
#   cmake -B build -DCMAKE_BUILD_TYPE=Release
#   cmake --build build --config Release
#
# Les binaires VST3/AU sont copiés automatiquement dans les dossiers système
# (COPY_PLUGIN_AFTER_BUILD TRUE).
# =============================================================================
cmake_minimum_required(VERSION 3.22)
project(GibsonVisualizer VERSION 1.0.0)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# --- JUCE (téléchargé automatiquement ; ou utilisez add_subdirectory(JUCE)) --
include(FetchContent)
FetchContent_Declare(
    JUCE
    GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
    GIT_TAG        8.0.4
    GIT_SHALLOW    TRUE
)
FetchContent_MakeAvailable(JUCE)

# =============================================================================
# 1) SENDER
# =============================================================================
juce_add_plugin(GibsonSender
    PRODUCT_NAME                "Gibson Sender"
    COMPANY_NAME                "YourCompany"
    PLUGIN_MANUFACTURER_CODE    Gbsn
    PLUGIN_CODE                 Gsnd
    FORMATS                     VST3 AU
    IS_SYNTH                    FALSE
    NEEDS_MIDI_INPUT            FALSE
    NEEDS_MIDI_OUTPUT           FALSE
    COPY_PLUGIN_AFTER_BUILD     TRUE
    VST3_CATEGORIES             "Analyzer" "Tools"
    AU_MAIN_TYPE                "kAudioUnitType_Effect"
)

target_sources(GibsonSender PRIVATE
    sender/SenderProcessor.cpp
)

target_compile_definitions(GibsonSender PRIVATE
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_VST3_CAN_REPLACE_VST2=0
)

target_link_libraries(GibsonSender PRIVATE
    juce::juce_audio_utils
    juce::juce_dsp
    PUBLIC
    juce::juce_recommended_config_flags
    juce::juce_recommended_lto_flags
    juce::juce_recommended_warning_flags
)

# =============================================================================
# 2) RECEIVER
# =============================================================================
juce_add_plugin(GibsonReceiver
    PRODUCT_NAME                "Gibson Receiver"
    COMPANY_NAME                "YourCompany"
    PLUGIN_MANUFACTURER_CODE    Gbsn
    PLUGIN_CODE                 Grcv
    FORMATS                     VST3 AU
    IS_SYNTH                    FALSE
    NEEDS_MIDI_INPUT            FALSE
    NEEDS_MIDI_OUTPUT           FALSE
    COPY_PLUGIN_AFTER_BUILD     TRUE
    VST3_CATEGORIES             "Analyzer" "Tools"
    AU_MAIN_TYPE                "kAudioUnitType_Effect"
)

target_sources(GibsonReceiver PRIVATE
    receiver/ReceiverEditor.cpp
)

target_compile_definitions(GibsonReceiver PRIVATE
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_VST3_CAN_REPLACE_VST2=0
    JUCE_OPENGL=1
)

target_link_libraries(GibsonReceiver PRIVATE
    juce::juce_audio_utils
    juce::juce_opengl
    PUBLIC
    juce::juce_recommended_config_flags
    juce::juce_recommended_lto_flags
    juce::juce_recommended_warning_flags
)
