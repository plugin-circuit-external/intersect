# INTERSECT as a WCLAP, see circuit-forge/cmake/circuit-forge.cmake for the two configurations. Submodules needed: signalsmith-stretch,
# signalsmith-linear, bungee and in it pffft and eigen.
cmake_minimum_required(VERSION 3.25)
project(intersect-wclap VERSION 0.20.2 LANGUAGES C CXX ASM)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
set(CIRCUIT_FORGE "${CMAKE_CURRENT_LIST_DIR}/../../circuit-forge" CACHE PATH "circuit-forge checkout")

set(CIRCUIT_FORGE_JUCE_DEFINITIONS
    JucePlugin_Name="INTERSECT" JucePlugin_Desc="INTERSECT" JucePlugin_Manufacturer="tucktuckg00se"
    JucePlugin_VersionString="${PROJECT_VERSION}" JucePlugin_IsSynth=1 JucePlugin_WantsMidiInput=1
    JucePlugin_ProducesMidiOutput=1 JucePlugin_IsMidiEffect=0 JucePlugin_EditorRequiresKeyboardFocus=1
    JUCE_USE_MP3AUDIOFORMAT=1)
include("${CIRCUIT_FORGE}/cmake/circuit-forge-juce.cmake")

set(ROOT "${CMAKE_CURRENT_LIST_DIR}/..")
set(SRC "${ROOT}/src")
set(BUNDLE "${CMAKE_BINARY_DIR}/intersect.wclap")

# Time stretching: Bungee with its FFT, as in the original's CMakeLists.txt. Signalsmith's are headers
set(BUNGEE "${ROOT}/bungee")
add_library(pffft OBJECT "${BUNGEE}/submodules/pffft/pffft.c" "${BUNGEE}/submodules/pffft/fftpack.c")
target_compile_options(pffft PRIVATE ${CIRCUIT_FORGE_COMPILE_OPTIONS} -ffast-math -fno-finite-math-only -w)
target_include_directories(pffft PRIVATE neon)
file(GLOB BUNGEE_SOURCES "${BUNGEE}/src/*.cpp")
list(FILTER BUNGEE_SOURCES EXCLUDE REGEX "/Assert.cpp$") # nothing in it without self-tests, but it wants signals
add_library(bungee OBJECT ${BUNGEE_SOURCES})
target_include_directories(bungee PUBLIC "${BUNGEE}" "${BUNGEE}/submodules/eigen" "${BUNGEE}/submodules")
target_compile_definitions(bungee PRIVATE BUNGEE_SELF_TEST=0 eigen_assert=BUNGEE_ASSERT1 EIGEN_DONT_PARALLELIZE=1 BUNGEE_VERSION="0.0.0")
target_compile_options(bungee PRIVATE ${CIRCUIT_FORGE_COMPILE_OPTIONS} -fwrapv -w)

circuit_forge_binary_data(FONTS BinaryData "${SRC}/ui/fonts/Inter_24pt-Regular.ttf" "${SRC}/ui/fonts/Inter_24pt-Bold.ttf")

# The engine: everything that isn't drawn
file(GLOB ENGINE "${SRC}/state/*.cpp" "${SRC}/params/*.cpp" "${SRC}/midi/*.cpp")
add_library(intersect_processor OBJECT left_out.cpp ${ENGINE} "${_juce}/juce_cryptography/juce_cryptography.cpp"
    "${SRC}/PluginProcessor.cpp" "${SRC}/ProcessorCommands.cpp" "${SRC}/ProcessorGroups.cpp" "${SRC}/ProcessorKitEdits.cpp"
    "${SRC}/PresetFile.cpp" "${SRC}/SettingsFile.cpp" "${SRC}/UpdateCheck.cpp" "${SRC}/urlimport/UrlImportLogic.cpp"
    "${SRC}/audio/SampleData.cpp" "${SRC}/audio/SliceManager.cpp" "${SRC}/audio/SliceEdits.cpp" "${SRC}/audio/SampleGroups.cpp"
    "${SRC}/audio/KitExport.cpp" "${SRC}/audio/VoicePool.cpp" "${SRC}/audio/GrainEngine.cpp" "${SRC}/audio/LazyChopEngine.cpp"
    "${SRC}/audio/StemSeparation.cpp" "${SRC}/audio/AuditionPlayer.cpp")
target_include_directories(intersect_processor PUBLIC "${CMAKE_CURRENT_LIST_DIR}" "${CMAKE_CURRENT_BINARY_DIR}/generated" "${SRC}"
    "${ROOT}" "${ROOT}/signalsmith-stretch" "${ROOT}/signalsmith-linear")
target_compile_definitions(intersect_processor PUBLIC INTERSECT_WEBCLAP=1 INTERSECT_HAS_ONNX_RUNTIME=0 INTERSECT_ORT_VERSION="1.24.2"
    JUCE_MODULE_AVAILABLE_juce_cryptography=1 $<$<NOT:$<STREQUAL:${CIRCUIT_FORGE_VARIANT},editor>>:INTERSECT_HEADLESS=1>)
target_compile_options(intersect_processor PRIVATE -w)
target_link_libraries(intersect_processor PUBLIC circuit_forge_juce bungee pffft)

if(CIRCUIT_FORGE_VARIANT STREQUAL "editor")
    file(GLOB EDITOR "${SRC}/ui/*.cpp" "${SRC}/ui/browser/*.cpp" "${SRC}/ui/settings/*.cpp")
    list(FILTER EDITOR EXCLUDE REGEX "(UrlImportPanel|StemSettingsPage|UrlImportSettingsPage).cpp$")
    file(GLOB THEME_FILES "${ROOT}/themes/*.intersectstyle")
    circuit_forge_binary_data(THEMES Themes ${THEME_FILES})
    add_executable(intersect_editor editor.cpp "${SRC}/PluginEditor.cpp" ${EDITOR} ${FONTS} ${THEMES})
    target_compile_options(intersect_editor PRIVATE -w)
    target_link_libraries(intersect_editor PRIVATE intersect_processor bungee pffft)
    circuit_forge_editor(intersect_editor BUNDLE "${BUNDLE}" PAGE "${CMAKE_CURRENT_LIST_DIR}/index.html")
else()
    add_executable(intersect_module module.cpp host_folder.cpp "${CIRCUIT_FORGE}/modules/wclap_juce/plugin.cpp")
    target_link_libraries(intersect_module PRIVATE intersect_processor bungee pffft)
    circuit_forge_memfs(intersect_module)
    circuit_forge_module(intersect_module BUNDLE "${BUNDLE}")
    add_custom_command(TARGET intersect_module POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy "${ROOT}/LICENSE" "${BUNDLE}/LICENSE" VERBATIM)
endif()
