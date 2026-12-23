cmake_minimum_required(VERSION 3.20)
project(siren_recomp C CXX)

set(CMAKE_C_STANDARD 23)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

set(CMAKE_C_FLAGS_RELEASE "-O2")
set(CMAKE_CXX_FLAGS_RELEASE "-O2")

option(PS2_DIAG "compile the entry histogram and the guest-store watch in" OFF)

find_package(Threads REQUIRED)
find_package(Vulkan REQUIRED)
find_package(PkgConfig REQUIRED)
pkg_check_modules(SDL3 REQUIRED IMPORTED_TARGET sdl3)

set(IMGUI_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/imgui")
set(IMGUI_SOURCES
    ${IMGUI_DIR}/imgui.cpp
    ${IMGUI_DIR}/imgui_draw.cpp
    ${IMGUI_DIR}/imgui_tables.cpp
    ${IMGUI_DIR}/imgui_widgets.cpp
    ${IMGUI_DIR}/backends/imgui_impl_sdl3.cpp
    ${IMGUI_DIR}/backends/imgui_impl_vulkan.cpp)
set_source_files_properties(${IMGUI_SOURCES} PROPERTIES COMPILE_OPTIONS "-w")

set(RUNTIME_SOURCES
    src/ps2_core.c
    src/ps2_hostprof.c
    src/ps2_hw.c
    src/ps2_gfxq.c
    src/ps2_gs.c
    src/ps2_vu.c
    src/ps2_ipu.c
    src/ps2_kernel.c
    src/ps2_memcard.c
    src/ps2_audio.c
    src/ps2_sif.c
    src/ps2_vfs.c
    src/ps2_hle_test.c
    src/ps2_hle_sif.c
    src/ps2_hle_cdvd.c
    src/ps2_hle_pad.c
    src/ps2_hle_libpad.c
    src/ps2_hle_iop.c
    src/ps2_video.c
    src/ps2_vk_handoff.c
    src/ps2_vk_texstore.c
    src/ps2_state.c
    src/ps2_memtrace.c
    src/ps2_capture.c
    src/ps2_statecap.c
    src/ps2_settings.c
    src/ps2_subs.c
    src/ps2_launcher_media.c
    src/ps2_i18n.c
    src/ps2_lang_es.c
    src/ps2_ui.cpp)

set(PS2_WARNINGS
    -fno-strict-aliasing
    -fwrapv
    $<$<COMPILE_LANGUAGE:C>:-frounding-math>
    -Wall -Wextra
    -Wno-unused-parameter -Wno-unused-variable -Wno-unused-but-set-variable
    $<$<COMPILE_LANGUAGE:CXX>:-fno-exceptions -fno-rtti>)

add_subdirectory(third_party/ps2xIOP EXCLUDE_FROM_ALL)
add_library(ps2iopx STATIC src/ps2_iopx.cpp)
target_include_directories(ps2iopx PUBLIC include)
target_link_libraries(ps2iopx PUBLIC ps2x::iop)
target_compile_features(ps2iopx PRIVATE cxx_std_20)
target_compile_options(ps2iopx PRIVATE -Wall -Wextra -Wno-unused-parameter)

add_library(ps2runtime STATIC ${RUNTIME_SOURCES} ${IMGUI_SOURCES})
target_include_directories(ps2runtime PUBLIC include
                           PRIVATE ${IMGUI_DIR} ${IMGUI_DIR}/backends)
target_link_libraries(ps2runtime PUBLIC Threads::Threads m ${CMAKE_DL_LIBS}
                                        PkgConfig::SDL3 Vulkan::Vulkan ps2iopx)
target_compile_options(ps2runtime PRIVATE ${PS2_WARNINGS})
cmake_path(GET CMAKE_CURRENT_SOURCE_DIR PARENT_PATH PS2_REPO_DIR)
target_compile_definitions(ps2runtime PRIVATE PS2_TOOLS_DIR="${PS2_REPO_DIR}/tools"
                                              PS2_SUBS_FILE="${PS2_REPO_DIR}/subs/es.tsv")
if(PS2_DIAG)
  target_compile_definitions(ps2runtime PUBLIC PS2_DIAG=1)
endif()
set_source_files_properties(src/ps2_vu.c src/ps2_gs.c src/ps2_hw.c
                            PROPERTIES COMPILE_OPTIONS "-O3")

find_program(GLSLC glslc REQUIRED)
set(SHADER_OUT "${CMAKE_BINARY_DIR}/shaders")
file(MAKE_DIRECTORY "${SHADER_OUT}")
set(SPV_FILES)
foreach(SH gs.vert gs.frag gs_zcopy.frag colclip.frag present.vert present.frag)
  add_custom_command(
    OUTPUT "${SHADER_OUT}/${SH}.spv"
    COMMAND "${GLSLC}" -O "${CMAKE_CURRENT_SOURCE_DIR}/shaders/${SH}"
            -o "${SHADER_OUT}/${SH}.spv"
    DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/shaders/${SH}"
    COMMENT "glslc ${SH}")
  list(APPEND SPV_FILES "${SHADER_OUT}/${SH}.spv")
endforeach()
add_custom_target(shaders ALL DEPENDS ${SPV_FILES})

set(PS2_GENERATED_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../work/generated" CACHE PATH
    "recompiler output for SCES_523.30")
file(GLOB GENERATED_SOURCES CONFIGURE_DEPENDS "${PS2_GENERATED_DIR}/ps2_code_*.c")
file(GLOB GENERATED_VU_SOURCES CONFIGURE_DEPENDS "${PS2_GENERATED_DIR}/ps2_vu1_*.c")

if(GENERATED_SOURCES)
  list(APPEND GENERATED_SOURCES
       "${PS2_GENERATED_DIR}/ps2_func_table.c"
       "${PS2_GENERATED_DIR}/ps2_image.c"
       "${PS2_GENERATED_DIR}/ps2_symbols.c")
  set_source_files_properties(${GENERATED_SOURCES} PROPERTIES
                              COMPILE_OPTIONS "-O1;-DPS2_GENERATED_CODE=1")
  add_executable(siren src/ps2_main.c ${GENERATED_SOURCES} ${GENERATED_VU_SOURCES})
  target_include_directories(siren PRIVATE "${PS2_GENERATED_DIR}")
  target_link_libraries(siren PRIVATE ps2runtime)
  target_compile_options(siren PRIVATE ${PS2_WARNINGS})
  target_link_options(siren PRIVATE -static-libstdc++ -static-libgcc)
  add_dependencies(siren shaders)
else()
  message(STATUS "No generated sources in ${PS2_GENERATED_DIR}: building the "
                 "runtime library only. Run, from tools/:\n"
                 "  python3 -m ps2recomp ../work/SCES_523.30 -o ../work/generated "
                 "--game ../config/SCES_523.30.json "
                 "--symbols ../config/SCES_523.30.sdk_symbols.json "
                 "--symbols ../config/SCES_523.30.manual_symbols.json "
                 "--overrides ../config/SCES_523.30.overrides.json")
endif()
if(GENERATED_SOURCES AND NOT GENERATED_VU_SOURCES)
  message(STATUS "No recompiled VU1 microprogram in ${PS2_GENERATED_DIR}: the "
                 "VU1 runs interpreted. Run, from tools/:\n"
                 "  python3 -m vumicro recomp ../work/SCES_523.30 --at 0x226400 "
                 "-o ../work/generated/ps2_vu1_siren_a.c --name siren_vu1_a")
endif()

include(CheckCSourceCompiles)
set(CMAKE_REQUIRED_FLAGS "-std=c23")
check_c_source_compiles("
void g(void){}
void f(void){ [[gnu::musttail]] return g(); }
int main(void){ f(); return 0; }" HAVE_MUSTTAIL)
if(NOT HAVE_MUSTTAIL)
  message(WARNING
    "This compiler has no musttail attribute. Cross-function guest loops will "
    "consume stack. GCC 15+ or Clang 13+ is required for a correct build.")
endif()
