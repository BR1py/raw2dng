cmake_minimum_required(VERSION 3.18)

project(raw2dng VERSION 0.3.0 LANGUAGES C CXX)

option(RAW2DNG_PORTABLE_LINUX "Link third-party Linux libraries statically" OFF)
if(RAW2DNG_PORTABLE_LINUX)
  if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")
    message(FATAL_ERROR "Portable Linux builds need Linux")
  endif()
  set(CMAKE_FIND_LIBRARY_SUFFIXES ".a")
  set(CMAKE_DISABLE_FIND_PACKAGE_OpenMP TRUE)
endif()

include(GNUInstallDirs)
find_package(PkgConfig REQUIRED)
find_package(JPEG REQUIRED)
find_package(Threads REQUIRED)
find_package(ZLIB REQUIRED)
find_package(SQLite3 REQUIRED)
include(FetchContent)
set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
set(EXIV2_BUILD_EXIV2_COMMAND OFF CACHE BOOL "" FORCE)
set(EXIV2_ENABLE_INIH OFF CACHE BOOL "" FORCE)
set(EXIV2_ENABLE_BROTLI OFF CACHE BOOL "" FORCE)
set(EXIV2_ARCHIVE "https://github.com/Exiv2/exiv2/archive/refs/tags/v0.28.9.tar.gz" CACHE STRING "Exiv2 source archive or URL")
FetchContent_Declare(exiv2
  URL "${EXIV2_ARCHIVE}"
  URL_HASH SHA256=700b76b97695b2fab4ef8c79619c68ae57d09e0c130724791cafbd39e0eb4aef)
FetchContent_MakeAvailable(exiv2)

pkg_check_modules(JXL REQUIRED IMPORTED_TARGET libjxl>=0.11 libjxl_threads>=0.11)

set(LIBDNGIO_SOURCE_DIR "" CACHE PATH "Source directory for libdngio 1.2.0")
if(NOT LIBDNGIO_SOURCE_DIR AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/../libdngio/CMakeLists.txt")
  get_filename_component(LIBDNGIO_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../libdngio" ABSOLUTE)
endif()
if(NOT LIBDNGIO_SOURCE_DIR)
  FetchContent_Declare(dngio_source
    URL https://github.com/BR1py/libdngio/archive/5e069f2d29aa5fa8642f27e01e53f40f66fb8f05.tar.gz)
  FetchContent_Populate(dngio_source)
  set(LIBDNGIO_SOURCE_DIR "${dngio_source_SOURCE_DIR}")
endif()

set(LIBRAW_SOURCE_ROOT "" CACHE PATH "Source directory for the LibRaw revision supported by libdngio")
if(NOT LIBRAW_SOURCE_ROOT)
  FetchContent_Declare(raw_source
    URL https://github.com/LibRaw/LibRaw/archive/c000f42d1fb1bd13d67481f2d79839593e94a4b2.tar.gz)
  FetchContent_Populate(raw_source)
  set(LIBRAW_SOURCE_ROOT "${raw_source_SOURCE_DIR}")
endif()
find_package(Git REQUIRED)
set(raw_patch "${LIBDNGIO_SOURCE_DIR}/patches/libraw.patch")
file(STRINGS "${LIBRAW_SOURCE_ROOT}/libraw/libraw.h" raw_patch_marker REGEX "native_finish_linear_dng")
set(DNGIO_LIBRAW_SOURCE_DIR "${LIBRAW_SOURCE_ROOT}")
if(NOT raw_patch_marker)
  set(DNGIO_LIBRAW_SOURCE_DIR "${CMAKE_CURRENT_BINARY_DIR}/patched-libraw")
  file(MAKE_DIRECTORY "${DNGIO_LIBRAW_SOURCE_DIR}")
  file(COPY "${LIBRAW_SOURCE_ROOT}/libraw" "${LIBRAW_SOURCE_ROOT}/src" "${LIBRAW_SOURCE_ROOT}/internal"
       DESTINATION "${DNGIO_LIBRAW_SOURCE_DIR}")
  execute_process(COMMAND "${CMAKE_COMMAND}" -E env "GIT_CEILING_DIRECTORIES=${CMAKE_CURRENT_BINARY_DIR}"
    "${GIT_EXECUTABLE}" apply "${raw_patch}"
    WORKING_DIRECTORY "${DNGIO_LIBRAW_SOURCE_DIR}" RESULT_VARIABLE raw_patch_result)
  if(NOT raw_patch_result EQUAL 0)
    message(FATAL_ERROR "The supplied LibRaw source does not match the libdngio patch")
  endif()
endif()

set(DNGIO_LIBRAW_SOURCE_DIR "${DNGIO_LIBRAW_SOURCE_DIR}" CACHE PATH "Patched LibRaw source for libdngio" FORCE)
add_subdirectory("${LIBDNGIO_SOURCE_DIR}" "${CMAKE_CURRENT_BINARY_DIR}/dngio" EXCLUDE_FROM_ALL)
# Reuse the Exiv2 target already built for raw2dng.
target_compile_definitions(dngio PRIVATE DNGIO_EXIF)
target_include_directories(dngio PRIVATE "${CMAKE_BINARY_DIR}")
target_link_libraries(dngio PRIVATE exiv2lib)
if(WIN32)
  target_link_libraries(dngio_libraw PRIVATE ws2_32)
endif()

# Refresh Git metadata on incremental builds without touching unchanged headers.
add_custom_target(raw2dng_build_info
  COMMAND "${CMAKE_COMMAND}" "-DHEADER=${CMAKE_CURRENT_BINARY_DIR}/build-info.h"
          -P "${CMAKE_CURRENT_SOURCE_DIR}/scripts/build-info.cmake"
  WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
  BYPRODUCTS "${CMAKE_CURRENT_BINARY_DIR}/build-info.h"
  VERBATIM)
add_executable(raw2dng src/raw2dng.cpp src/embedded-lens.cpp)
add_dependencies(raw2dng raw2dng_build_info)
target_include_directories(raw2dng PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
target_compile_definitions(raw2dng PRIVATE
  RAW2DNG_VERSION="${PROJECT_VERSION}"
  RAW2DNG_BUILD="${CMAKE_SYSTEM_NAME} ${CMAKE_SYSTEM_PROCESSOR} $<CONFIG>"
  RAW2DNG_COMPILER="${CMAKE_CXX_COMPILER_ID} ${CMAKE_CXX_COMPILER_VERSION}")
set_target_properties(raw2dng PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED YES)
target_include_directories(raw2dng BEFORE PRIVATE ${JXL_INCLUDE_DIRS})
target_compile_options(raw2dng PRIVATE -Wall -Wextra -Wpedantic)
if(RAW2DNG_PORTABLE_LINUX)
  # pkg-config's static list includes indirect JPEG XL dependencies.
  foreach(library IN LISTS JXL_STATIC_LIBRARIES)
    if(library STREQUAL "stdc++")
      continue() # The C++ driver adds this via -static-libstdc++.
    endif()
    if(library MATCHES "^(m|pthread|dl|rt)$")
      list(APPEND codec_libraries "${library}")
    else()
      find_library(archive_${library} NAMES "${library}" HINTS ${JXL_STATIC_LIBRARY_DIRS} REQUIRED)
      list(APPEND codec_libraries "${archive_${library}}")
    endif()
  endforeach()
  # libdngio also uses this target. Apply the static codec list for both consumers.
  set_property(TARGET PkgConfig::JXL PROPERTY INTERFACE_LINK_LIBRARIES "${codec_libraries}")
  target_link_options(raw2dng PRIVATE -static-libstdc++ -static-libgcc)
endif()
target_link_libraries(raw2dng PRIVATE
  dngio dngio::libraw exiv2lib PkgConfig::JXL
  JPEG::JPEG ZLIB::ZLIB SQLite::SQLite3 Threads::Threads ${CMAKE_DL_LIBS})

if(MINGW)
  enable_language(RC)
  target_sources(raw2dng PRIVATE src/raw2dng.rc)
  set_source_files_properties(src/raw2dng.rc PROPERTIES OBJECT_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/raw2dng.manifest")
  target_link_options(raw2dng PRIVATE -municode)
  target_link_libraries(raw2dng PRIVATE ole32)
endif()

install(TARGETS raw2dng RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(FILES helpers/build_profile_index.py helpers/extract-adobe-profiles.py
  DESTINATION ${CMAKE_INSTALL_DATADIR}/raw2dng/helpers)
install(PROGRAMS helpers/build_profile_index.sh helpers/extract-adobe-profiles.sh
  DESTINATION ${CMAKE_INSTALL_DATADIR}/raw2dng/helpers)
