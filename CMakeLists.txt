cmake_minimum_required(VERSION 3.20)
project(rs2 C)
set(CMAKE_C_STANDARD 11)
set(CMAKE_C_EXTENSIONS ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "" FORCE)
endif()
if(NOT CMAKE_C_COMPILER_ID MATCHES "Clang")
  message(FATAL_ERROR "The recompiled code needs guaranteed tail calls: use Clang (-DCMAKE_C_COMPILER=clang)")
endif()

# generated/ is produced from your own disc by: python3 tools/setup.py <game.cue>
option(RS2_STANDALONE "Leave the game's code out, as in the downloads. The result runs it from the player's disc (runtime/play.c)." OFF)
set(GAME_DIR ${CMAKE_SOURCE_DIR}/generated)
if(RS2_STANDALONE)
  set(GAME_DIR ${CMAKE_SOURCE_DIR}/standalone)
endif()
file(GLOB GENERATED CONFIGURE_DEPENDS ${GAME_DIR}/*.c)
if(NOT GENERATED)
  message(FATAL_ERROR "No recompiled code. Run: python3 tools/setup.py \"/path/to/Rollcage Stage II.cue\", or leave it out with -DRS2_STANDALONE=ON")
endif()
add_library(rs2_game OBJECT ${GENERATED})
target_include_directories(rs2_game PRIVATE runtime ${GAME_DIR})
target_compile_options(rs2_game PRIVATE -O2 -w)

set(RS2_VERSION "" CACHE STRING "Set for the downloads, such as 1.2.0: the launcher then looks for newer versions")

find_package(SDL3 3.2 REQUIRED CONFIG)
find_program(GLSLC glslc REQUIRED)
set(SPV)
foreach(s prim.vert prim.frag solid.frag again.frag blit.vert blit.frag)
  set(o ${CMAKE_BINARY_DIR}/shaders/${s}.h)
  add_custom_command(OUTPUT ${o} COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_BINARY_DIR}/shaders
    COMMAND ${GLSLC} -O -mfmt=c -o ${o} ${CMAKE_SOURCE_DIR}/runtime/shaders/${s}
    DEPENDS ${CMAKE_SOURCE_DIR}/runtime/shaders/${s} VERBATIM)
  list(APPEND SPV ${o})
endforeach()

foreach(f title:Orbitron-Black text:Inter-Medium)
  string(REPLACE ":" ";" f ${f})
  list(GET f 0 n)
  list(GET f 1 t)
  set(o ${CMAKE_BINARY_DIR}/shaders/font_${n}.h)
  add_custom_command(OUTPUT ${o} COMMAND ${CMAKE_COMMAND} -DIN=${CMAKE_SOURCE_DIR}/assets/fonts/${t}.ttf -DOUT=${o} -DNAME=font_${n} -P ${CMAKE_SOURCE_DIR}/cmake/embed.cmake
    DEPENDS ${CMAKE_SOURCE_DIR}/assets/fonts/${t}.ttf ${CMAKE_SOURCE_DIR}/cmake/embed.cmake VERBATIM)
  list(APPEND SPV ${o})
endforeach()

foreach(f logo:assets/logo-launcher button_cross:mods/vector-ui/vectors/button-cross button_triangle:mods/vector-ui/vectors/button-triangle button_square:assets/buttons/square button_tab:assets/buttons/tab
    button_signal_1:assets/buttons/signal-1 button_signal_2:assets/buttons/signal-2 button_signal_3:assets/buttons/signal-3 button_signal_4:assets/buttons/signal-4
    button_download:assets/buttons/download button_exit:assets/buttons/exit
    flag_europe:assets/flags/europe flag_usa:assets/flags/usa)
  string(REPLACE ":" ";" f ${f})
  list(GET f 0 n)
  list(GET f 1 t)
  set(o ${CMAKE_BINARY_DIR}/shaders/${n}.h)
  add_custom_command(OUTPUT ${o} COMMAND ${CMAKE_COMMAND} -DIN=${CMAKE_SOURCE_DIR}/${t}.svg -DOUT=${o} -DNAME=${n} -P ${CMAKE_SOURCE_DIR}/cmake/embed.cmake
    DEPENDS ${CMAKE_SOURCE_DIR}/${t}.svg ${CMAKE_SOURCE_DIR}/cmake/embed.cmake VERBATIM)
  list(APPEND SPV ${o})
endforeach()

if(UNIX AND NOT APPLE)                 # macOS takes the icon from the app, Windows from the program file
  set(o ${CMAKE_BINARY_DIR}/shaders/window_icon.h)
  add_custom_command(OUTPUT ${o} COMMAND ${CMAKE_COMMAND} -DIN=${CMAKE_SOURCE_DIR}/assets/icons/window.bmp -DOUT=${o} -DNAME=window_icon_bmp -P ${CMAKE_SOURCE_DIR}/cmake/embed.cmake
    DEPENDS ${CMAKE_SOURCE_DIR}/assets/icons/window.bmp ${CMAKE_SOURCE_DIR}/cmake/embed.cmake VERBATIM)
  list(APPEND SPV ${o})
endif()

file(GLOB RUNTIME CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/runtime/*.c)
add_executable(rs2 ${RUNTIME} ${SPV} $<TARGET_OBJECTS:rs2_game>)
target_include_directories(rs2 PRIVATE runtime ${GAME_DIR} ${CMAKE_BINARY_DIR}/shaders)
# What the launcher shows: the version, or in other builds the last one and the commits since, such as 1.2.1+12
set(shown "${RS2_VERSION}")
find_package(Git QUIET)
if(NOT shown AND GIT_FOUND)
  execute_process(COMMAND ${GIT_EXECUTABLE} describe --tags --long --match "v[0-9]*" WORKING_DIRECTORY ${CMAKE_SOURCE_DIR} OUTPUT_VARIABLE since ERROR_QUIET)
  if(since MATCHES "^v(.+)-([0-9]+)-g[0-9a-f]+")
    set(shown "${CMAKE_MATCH_1}+${CMAKE_MATCH_2}")
    string(REGEX REPLACE "[+]0$" "" shown "${shown}")
  endif()
  execute_process(COMMAND ${GIT_EXECUTABLE} rev-parse --git-path logs/HEAD WORKING_DIRECTORY ${CMAKE_SOURCE_DIR} OUTPUT_VARIABLE log OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
  get_filename_component(log "${log}" ABSOLUTE BASE_DIR ${CMAKE_SOURCE_DIR})
  if(log AND EXISTS "${log}" AND NOT IS_DIRECTORY "${log}")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${log}")      # look again after every commit
  endif()
endif()
set_source_files_properties(runtime/update.c PROPERTIES COMPILE_DEFINITIONS "RS2_VERSION=\"${RS2_VERSION}\";RS2_SHOWN=\"${shown}\"")
target_compile_options(rs2 PRIVATE -O2 -Wall -Wextra -Wno-parentheses)
option(RS2_CHECK_NATIVE "For testing: run the game's own version of every function in native.c too, and compare what they did" OFF)
if(RS2_CHECK_NATIVE)
  target_compile_definitions(rs2 PRIVATE RS2_CHECK_NATIVE)
endif()
# Each operation of the interpreter should end in a jump of its own, which a processor predicts best. Newer versions of Clang join them all to compile faster, unless told otherwise.
include(CheckCSourceCompiles)
set(CMAKE_REQUIRED_FLAGS "-mllvm -tail-dup-pred-size=1000 -mllvm -tail-dup-succ-size=1000")
check_c_source_compiles("int main(void) { return 0; }" RS2_OWN_JUMPS)
unset(CMAKE_REQUIRED_FLAGS)
if(RS2_OWN_JUMPS)
  set_source_files_properties(runtime/play.c PROPERTIES COMPILE_OPTIONS "-mllvm;-tail-dup-pred-size=1000;-mllvm;-tail-dup-succ-size=1000")
endif()

# How often each part of the program runs in a race: tools/make_profile.py writes that down, and the compiler lays out the code for it.
# What has changed since is compiled as usual. Without llvm-profdata, all of it is.
option(RS2_RECORD_PROFILE "Only for tools/make_profile.py: count how often everything runs" OFF)
if(RS2_RECORD_PROFILE)
  target_compile_options(rs2 PRIVATE -fprofile-instr-generate)
  target_link_options(rs2 PRIVATE -fprofile-instr-generate)
else()
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS cmake/rs2.proftext)
  execute_process(COMMAND ${CMAKE_C_COMPILER} -print-prog-name=llvm-profdata OUTPUT_VARIABLE beside OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
  find_program(LLVM_PROFDATA NAMES "${beside}" llvm-profdata)
  set(o ${CMAKE_BINARY_DIR}/rs2.profdata)
  if(LLVM_PROFDATA)
    execute_process(COMMAND ${LLVM_PROFDATA} merge -o ${o}.new ${CMAKE_SOURCE_DIR}/cmake/rs2.proftext RESULT_VARIABLE failed)
  endif()
  if(LLVM_PROFDATA AND NOT failed)
    configure_file(${o}.new ${o} COPYONLY)               # only if it is different, or everything would be compiled again
    target_compile_options(rs2 PRIVATE -fprofile-instr-use=${o} -Wno-profile-instr-unprofiled -Wno-profile-instr-out-of-date)
    set_property(SOURCE ${RUNTIME} APPEND PROPERTY OBJECT_DEPENDS ${o})
    message(STATUS "Compiling for how the program is used: cmake/rs2.proftext")
  else()
    message(STATUS "No llvm-profdata: the program will be about a tenth slower")
  endif()
endif()
target_link_libraries(rs2 PRIVATE SDL3::SDL3 m ${CMAKE_DL_LIBS})
set_target_properties(rs2 PROPERTIES ENABLE_EXPORTS ON)

if(WIN32)
  enable_language(RC)
  target_sources(rs2 PRIVATE cmake/rs2.rc)
  set_source_files_properties(cmake/rs2.rc PROPERTIES INCLUDE_DIRECTORIES "${CMAKE_SOURCE_DIR}/assets;${CMAKE_SOURCE_DIR}/cmake"
    OBJECT_DEPENDS "${CMAKE_SOURCE_DIR}/assets/icon.ico;${CMAKE_SOURCE_DIR}/cmake/rs2.manifest")
  set_target_properties(rs2 PROPERTIES WIN32_EXECUTABLE ON)     # no console window beside the launcher
  target_link_options(rs2 PRIVATE -static)                      # needs no libraries but SDL
  target_link_libraries(rs2 PRIVATE pthread ws2_32)
elseif(NOT APPLE)
  # cmake --install <build folder> --prefix ~/.local puts the game in the app menu
  include(GNUInstallDirs)
  install(TARGETS rs2)
  install(FILES cmake/rs2-uncaged.desktop DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
  foreach(s 16 24 32 48 64 128 256)
    install(FILES assets/icons/${s}.png DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/${s}x${s}/apps RENAME rs2-uncaged.png)
  endforeach()
  install(FILES assets/icon.svg DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps RENAME rs2-uncaged.svg)
endif()
