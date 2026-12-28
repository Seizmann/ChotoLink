cmake_minimum_required(VERSION 3.24)

project(chotolink
  VERSION 0.1.0
  DESCRIPTION "A high-performance URL shortener written in C++"
  LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

option(CHOTOLINK_BUILD_TESTS "Build the ChotoLink test suite" ON)

include(FetchContent)

# --- Dependencies (pinned) ---------------------------------------------------
# Standalone Asio, required by Crow. Header-only; we only need its include
# directory, so its own build system is skipped via a dummy SOURCE_SUBDIR.
FetchContent_Declare(asio
  GIT_REPOSITORY https://github.com/chriskohlhoff/asio.git
  GIT_TAG asio-1-39-0
  GIT_SHALLOW TRUE
  SOURCE_SUBDIR cmake-nonexistent)
FetchContent_MakeAvailable(asio)
set(ASIO_INCLUDE_DIR "${asio_SOURCE_DIR}/asio/include"
  CACHE PATH "Path to the standalone Asio headers" FORCE)

# Crow HTTP framework.
set(CROW_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(CROW_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(CROW_INSTALL OFF CACHE BOOL "" FORCE)
FetchContent_Declare(Crow
  GIT_REPOSITORY https://github.com/CrowCpp/Crow.git
  GIT_TAG v1.3.5
  GIT_SHALLOW TRUE)
FetchContent_MakeAvailable(Crow)

# --- Embedded web assets -----------------------------------------------------
# web/index.html and the favicon are baked into the binary at build time, so
# the deployed artifact is a single executable (plus the SQLite file later).
set(CHOTOLINK_GENERATED_DIR "${CMAKE_CURRENT_BINARY_DIR}/generated")
file(MAKE_DIRECTORY "${CHOTOLINK_GENERATED_DIR}")

function(chotolink_embed_file input variable output_header)
  add_custom_command(
    OUTPUT "${CHOTOLINK_GENERATED_DIR}/${output_header}"
    COMMAND "${CMAKE_COMMAND}"
      -DINPUT_FILE=${CMAKE_CURRENT_SOURCE_DIR}/${input}
      -DOUTPUT_FILE=${CHOTOLINK_GENERATED_DIR}/${output_header}
      -DVARIABLE_NAME=${variable}
      -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/EmbedFile.cmake"
    DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/${input}"
            "${CMAKE_CURRENT_SOURCE_DIR}/cmake/EmbedFile.cmake"
    COMMENT "Embedding ${input}"
    VERBATIM)
endfunction()

chotolink_embed_file(web/index.html kIndexHtml index_html.hpp)
chotolink_embed_file(assets/icon.svg kFaviconSvg favicon_svg.hpp)

# --- Application -------------------------------------------------------------
add_library(chotolink_core
  src/app.cpp
  src/config.cpp
  "${CHOTOLINK_GENERATED_DIR}/index_html.hpp"
  "${CHOTOLINK_GENERATED_DIR}/favicon_svg.hpp")
target_include_directories(chotolink_core
  PUBLIC src
  PRIVATE "${CHOTOLINK_GENERATED_DIR}")
target_link_libraries(chotolink_core PUBLIC Crow::Crow)

add_executable(chotolink src/main.cpp)
target_link_libraries(chotolink PRIVATE chotolink_core)

# Warnings as errors for our own code. Dependency headers are included as
# SYSTEM headers so their warnings never fail our build.
foreach(target chotolink_core chotolink)
  if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(${target} PRIVATE
      -Wall -Wextra -Wpedantic -Werror)
  elseif(MSVC)
    target_compile_options(${target} PRIVATE /W4 /WX)
  endif()
endforeach()
get_target_property(_crow_include_dirs Crow::Crow INTERFACE_INCLUDE_DIRECTORIES)
if(_crow_include_dirs)
  target_include_directories(chotolink_core SYSTEM PUBLIC ${_crow_include_dirs})
endif()

# --- Tests -------------------------------------------------------------------
if(CHOTOLINK_BUILD_TESTS)
  enable_testing()
  FetchContent_Declare(Catch2
    GIT_REPOSITORY https://github.com/catchorg/Catch2.git
    GIT_TAG v3.16.1
    GIT_SHALLOW TRUE)
  FetchContent_MakeAvailable(Catch2)

  add_executable(chotolink_tests tests/test_foundation.cpp)
  target_link_libraries(chotolink_tests
    PRIVATE chotolink_core Catch2::Catch2WithMain)
  if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(chotolink_tests PRIVATE
      -Wall -Wextra -Wpedantic -Werror)
  endif()

  include(Catch)
  catch_discover_tests(chotolink_tests)
endif()

install(TARGETS chotolink RUNTIME DESTINATION bin)
