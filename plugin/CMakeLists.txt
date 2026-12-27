# SIDstring: VST3 / AU / Standalone audio effect. A guitar on its input plays the C64U's SIDs.
juce_add_plugin(SidString
    COMPANY_NAME             "MidiSid"
    BUNDLE_ID                "com.midisid.sidstring"
    PLUGIN_MANUFACTURER_CODE Msid
    PLUGIN_CODE              Sstr
    FORMATS                  VST3 AU Standalone
    PRODUCT_NAME             "SIDstring"
    ICON_BIG                 ${CMAKE_SOURCE_DIR}/docs/icon.png   # made by tools/make_icon.py
    IS_SYNTH                 FALSE
    NEEDS_MIDI_INPUT         FALSE
    NEEDS_MIDI_OUTPUT        FALSE
    IS_MIDI_EFFECT           FALSE
    COPY_PLUGIN_AFTER_BUILD  ${SIDSTRING_COPY_PLUGINS}
    AU_MAIN_TYPE             kAudioUnitType_Effect
    VST3_CATEGORIES          Fx
    HARDENED_RUNTIME_ENABLED TRUE
    HARDENED_RUNTIME_OPTIONS com.apple.security.device.audio-input
    MICROPHONE_PERMISSION_ENABLED TRUE
    MICROPHONE_PERMISSION_TEXT "SIDstring listens to the guitar on your audio interface's input to play the C64's SID chips."
    PLIST_TO_MERGE           "<plist><dict><key>NSLocalNetworkUsageDescription</key><string>SIDstring finds your C64 Ultimate on your local network and plays its SID chips over it.</string></dict></plist>")

set(APPKIT ${CMAKE_SOURCE_DIR}/appkit)
set(SIDSTRING_APPKIT_SOURCES
    ${APPKIT}/AudioStreamReceiver.cpp
    ${APPKIT}/C64Link.cpp
    ${APPKIT}/InstanceLock.cpp
    ${APPKIT}/LocalNetwork.cpp
    ${APPKIT}/MixerPan.cpp
    ${APPKIT}/SidMatch.cpp
    ${APPKIT}/SidRestore.cpp
    ${APPKIT}/SoftDecay.cpp
    ${APPKIT}/Sounds.cpp
    ${APPKIT}/Ui.cpp)

target_sources(SidString PRIVATE
    ${SIDSTRING_APPKIT_SOURCES}
    Source/PluginEditor.cpp
    Source/PluginProcessor.cpp)
target_include_directories(SidString PRIVATE Source ${APPKIT})

target_sources(SidString_Standalone PRIVATE Source/StandaloneApp.cpp)
target_compile_definitions(SidString_Standalone PRIVATE JUCE_USE_CUSTOM_PLUGIN_STANDALONE_APP=1)

target_compile_definitions(SidString PUBLIC
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_VST3_CAN_REPLACE_VST2=0)

if(SIDSTRING_ASIO)   # Windows: see the top-level CMakeLists.txt
    target_compile_definitions(SidString PUBLIC JUCE_ASIO=1)
    target_include_directories(SidString PRIVATE ${asiosdk_SOURCE_DIR}/common)
endif()

target_link_libraries(SidString
    PRIVATE
        msid::core
        sstr::dsp
        juce::juce_audio_utils
        "$<$<PLATFORM_ID:Darwin>:-framework Network>"    # LocalNetwork.cpp
    PUBLIC
        juce::juce_recommended_config_flags
        juce::juce_recommended_lto_flags
        juce::juce_recommended_warning_flags)

# Headless tests: the real processor and C64Link against SIDwire's fake C64U on localhost.
if(SIDSTRING_BUILD_TESTS)
    juce_add_console_app(sidstring-tests PRODUCT_NAME "sidstring-tests")
    target_sources(sidstring-tests PRIVATE
        tests/LinkTests.cpp
        ${SIDSTRING_APPKIT_SOURCES}
        Source/PluginEditor.cpp
        Source/PluginProcessor.cpp)
    target_include_directories(sidstring-tests PRIVATE Source ${APPKIT} ${CMAKE_SOURCE_DIR}/external/sidwire/cpp/core/tests ${CMAKE_SOURCE_DIR}/dsp/tests)
    target_compile_definitions(sidstring-tests PRIVATE
        JucePlugin_Name="SIDstring"
        JUCE_WEB_BROWSER=0
        JUCE_USE_CURL=0
        JUCE_MODAL_LOOPS_PERMITTED=1)
    target_link_libraries(sidstring-tests
        PRIVATE
            msid::core
            sstr::dsp
            juce::juce_audio_utils
            "$<$<PLATFORM_ID:Darwin>:-framework Network>"
            Catch2::Catch2
        PUBLIC
            juce::juce_recommended_config_flags
            juce::juce_recommended_warning_flags)
    catch_discover_tests(sidstring-tests)
endif()
