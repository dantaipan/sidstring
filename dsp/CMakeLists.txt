# SIDstring's DSP: onset detection, pitch tracking, the guitar voicer. Plain C++, no JUCE.
add_library(sstr_dsp STATIC
    src/Fft.cpp
    src/GuitarVoicer.cpp
    src/HumFilter.cpp
    src/Mpm.cpp
    src/NeckGuess.cpp
    src/PitchTracker.cpp)
add_library(sstr::dsp ALIAS sstr_dsp)
target_include_directories(sstr_dsp PUBLIC include)
target_compile_features(sstr_dsp PUBLIC cxx_std_20)
set_target_properties(sstr_dsp PROPERTIES POSITION_INDEPENDENT_CODE ON)
if(NOT MSVC)
    target_compile_options(sstr_dsp PRIVATE -Wall -Wextra -Wconversion -Wno-sign-conversion)
endif()

if(SIDSTRING_BUILD_TESTS)
    add_executable(sstr-dsp-tests tests/TrackerTests.cpp)
    target_link_libraries(sstr-dsp-tests PRIVATE sstr::dsp Catch2::Catch2WithMain)
    target_compile_definitions(sstr-dsp-tests PRIVATE SSTR_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
    catch_discover_tests(sstr-dsp-tests)

    add_executable(sstr-track-report tests/track_report.cpp)
    target_link_libraries(sstr-track-report PRIVATE sstr::dsp)

    add_executable(sstr-notes tests/notes.cpp)   # probes/compare
    target_link_libraries(sstr-notes PRIVATE sstr::dsp)
endif()
