# Build for the mayhem/ layer: pyrowave (built as upstream's own CMakeLists does as a sub-project),
# Granite from the pinned, pre-fetched copy under /opt/toolchains/deps, plus the harnesses.
cmake_minimum_required(VERSION 3.20)
project(pyrowave-mayhem LANGUAGES CXX C)
set(CMAKE_CXX_STANDARD 14)
set(CMAKE_C_STANDARD 99)

set(GRANITE_DIR "/opt/toolchains/deps/granite-53090429/src" CACHE PATH "pinned Granite checkout")
get_filename_component(PYROWAVE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/.." ABSOLUTE)

# Same Granite configuration upstream's top-level build uses without PYROWAVE_UTILS.
set(GRANITE_FFMPEG OFF CACHE BOOL "" FORCE)
set(GRANITE_FFMPEG_VULKAN OFF CACHE BOOL "" FORCE)
set(GRANITE_VULKAN_SHADER_MANAGER_RUNTIME_COMPILER OFF CACHE BOOL "" FORCE)
set(GRANITE_SHADER_COMPILER_OPTIMIZE OFF CACHE BOOL "" FORCE)
set(GRANITE_POSITION_INDEPENDENT ON CACHE BOOL "" FORCE)
set(GRANITE_SHIPPING ON CACHE BOOL "" FORCE)
set(GRANITE_VULKAN_SPIRV_CROSS OFF CACHE BOOL "" FORCE)
set(GRANITE_VULKAN_SYSTEM_HANDLES OFF CACHE BOOL "" FORCE)
set(GRANITE_RENDERER OFF CACHE BOOL "" FORCE)
set(GRANITE_VULKAN_FOSSILIZE OFF CACHE BOOL "" FORCE)
set(GRANITE_PLATFORM "null" CACHE STRING "" FORCE)
add_subdirectory(${GRANITE_DIR} granite EXCLUDE_FROM_ALL)
add_subdirectory(${PYROWAVE_DIR} pyrowave EXCLUDE_FROM_ALL)

set(OUT_DIR "$ENV{SRC}" CACHE PATH "where binaries land")
if (NOT OUT_DIR)
    set(OUT_DIR "${PYROWAVE_DIR}")
endif()

set(MAYHEM_MODE "fuzz" CACHE STRING "fuzz = sanitized harnesses, test = selftest")

if (MAYHEM_MODE STREQUAL "fuzz")
    add_library(lsan_off OBJECT lsan_off.cc)  # object, not archive: ASan only references the hook weakly
    set(STANDALONE_OBJ "${CMAKE_CURRENT_BINARY_DIR}/standalone_main.o")
    set(STANDALONE_SRC "$ENV{STANDALONE_FUZZ_MAIN}")
    # The driver is C: compile it as C so LLVMFuzzerTestOneInput keeps C linkage.
    add_library(standalone_main OBJECT ${STANDALONE_SRC})

    foreach (h fuzz_decoder fuzz_encoder fuzz_y4m)
        if (h STREQUAL "fuzz_y4m")
            set(libs pyrowave-utils)
        else()
            set(libs pyrowave granite-vulkan granite-math pyrowave-utils -pthread)
        endif()
        add_executable(${h} ${h}.cpp $<TARGET_OBJECTS:lsan_off>)
        target_link_libraries(${h} PRIVATE ${libs})
        target_link_options(${h} PRIVATE $ENV{LIB_FUZZING_ENGINE})
        set_target_properties(${h} PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${OUT_DIR})

        add_executable(${h}-standalone ${h}.cpp $<TARGET_OBJECTS:standalone_main> $<TARGET_OBJECTS:lsan_off>)
        target_link_libraries(${h}-standalone PRIVATE ${libs})
        set_target_properties(${h}-standalone PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${OUT_DIR})
    endforeach()
else()
    add_executable(selftest selftest.cpp)
    target_link_libraries(selftest PRIVATE pyrowave granite-vulkan granite-math pyrowave-utils -pthread)
    set_target_properties(selftest PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${OUT_DIR}/mayhem)
endif()
