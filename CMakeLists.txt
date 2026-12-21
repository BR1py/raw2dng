cmake_minimum_required(VERSION 3.18)

project(raw2dng VERSION 0.1.0 LANGUAGES CXX)

option(RAW2DNG_PORTABLE_LINUX "Link third-party Linux libraries statically" OFF)
if(RAW2DNG_PORTABLE_LINUX)
  if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux" OR NOT LIBRAW_SOURCE_ROOT)
    message(FATAL_ERROR "Portable Linux builds need Linux and LIBRAW_SOURCE_ROOT")
  endif()
  set(CMAKE_FIND_LIBRARY_SUFFIXES ".a")
  set(CMAKE_DISABLE_FIND_PACKAGE_OpenMP TRUE)
endif()

include(GNUInstallDirs)
find_package(PkgConfig REQUIRED)
find_package(JPEG REQUIRED)
find_package(Threads REQUIRED)
find_package(ZLIB REQUIRED)
find_library(HWY_LIBRARY NAMES hwy REQUIRED)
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

if((WIN32 OR RAW2DNG_PORTABLE_LINUX) AND LIBRAW_SOURCE_ROOT)
  add_subdirectory(scripts/libraw EXCLUDE_FROM_ALL)
  if(WIN32)
    target_link_libraries(raw PRIVATE ws2_32)
  endif()
  set(raw_library raw)
else()
  pkg_check_modules(LIBRAW REQUIRED IMPORTED_TARGET libraw>=0.22)
  set(raw_library PkgConfig::LIBRAW)
endif()
pkg_check_modules(TIFF REQUIRED IMPORTED_TARGET libtiff-4)
pkg_check_modules(JXL REQUIRED IMPORTED_TARGET libjxl>=0.11 libjxl_threads>=0.11)

set(DNG_SDK_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/external/adobe-dng-sdk"
    CACHE PATH "Adobe DNG SDK directory containing source/dng_host.h")

if(NOT EXISTS "${DNG_SDK_ROOT}/source/dng_host.h")
  message(FATAL_ERROR "Adobe DNG SDK not found at DNG_SDK_ROOT=${DNG_SDK_ROOT}")
endif()

file(GLOB DNG_SDK_SOURCES CONFIGURE_DEPENDS "${DNG_SDK_ROOT}/source/*.cpp")
list(REMOVE_ITEM DNG_SDK_SOURCES
  "${DNG_SDK_ROOT}/source/dng_validate.cpp"
  "${DNG_SDK_ROOT}/source/dng_update_meta.cpp"
  "${DNG_SDK_ROOT}/source/dng_xmp.cpp"
  "${DNG_SDK_ROOT}/source/dng_xmp_sdk.cpp")

add_library(raw2dng_dngsdk STATIC ${DNG_SDK_SOURCES})
target_compile_features(raw2dng_dngsdk PUBLIC cxx_std_17)
target_compile_definitions(raw2dng_dngsdk PUBLIC
  qDNGUseXMP=0 qDNGXMPFiles=0 qDNGXMPDocOps=0
  qDNGUseLibJPEG=1)
if(WIN32)
  target_compile_definitions(raw2dng_dngsdk PUBLIC qWinOS=1 WIN_ENV=1 NOMINMAX _USE_MATH_DEFINES)
else()
  target_compile_definitions(raw2dng_dngsdk PUBLIC qLinux=1 UNIX_ENV=1)
endif()
target_include_directories(raw2dng_dngsdk SYSTEM PUBLIC "${DNG_SDK_ROOT}/source")
target_include_directories(raw2dng_dngsdk SYSTEM PRIVATE ${JXL_INCLUDE_DIRS})
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
  target_compile_options(raw2dng_dngsdk PRIVATE -w)
  target_compile_options(raw2dng_dngsdk PRIVATE -include "${CMAKE_CURRENT_SOURCE_DIR}/scripts/dng-sdk-compat.h")
endif()

# Refresh Git metadata on incremental builds without touching unchanged headers.
add_custom_target(raw2dng_build_info
  COMMAND "${CMAKE_COMMAND}" "-DHEADER=${CMAKE_CURRENT_BINARY_DIR}/build-info.h"
          -P "${CMAKE_CURRENT_SOURCE_DIR}/scripts/build-info.cmake"
  WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
  BYPRODUCTS "${CMAKE_CURRENT_BINARY_DIR}/build-info.h"
  VERBATIM)
add_executable(raw2dng src/raw2dng.cpp)
add_dependencies(raw2dng raw2dng_build_info)
target_include_directories(raw2dng PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
set(sdk_description "external")
if(DNG_SDK_ROOT STREQUAL "${CMAKE_CURRENT_SOURCE_DIR}/external/adobe-dng-sdk")
  set(sdk_description "1.7.1 build 2724 (bundled, patched)")
endif()
target_compile_definitions(raw2dng PRIVATE
  RAW2DNG_VERSION="${PROJECT_VERSION}"
  RAW2DNG_SDK="${sdk_description}"
  RAW2DNG_BUILD="${CMAKE_SYSTEM_NAME} ${CMAKE_SYSTEM_PROCESSOR} $<CONFIG>"
  RAW2DNG_COMPILER="${CMAKE_CXX_COMPILER_ID} ${CMAKE_CXX_COMPILER_VERSION}")
set_target_properties(raw2dng PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED YES)
target_include_directories(raw2dng BEFORE PRIVATE ${JXL_INCLUDE_DIRS})
target_compile_options(raw2dng PRIVATE -Wall -Wextra -Wpedantic)
if(RAW2DNG_PORTABLE_LINUX)
  # pkg-config's static lists include indirect codec dependencies.
  foreach(module TIFF JXL)
    foreach(library IN LISTS ${module}_STATIC_LIBRARIES)
      if(library STREQUAL "stdc++")
        continue() # The C++ driver adds this via -static-libstdc++.
      endif()
      if(library MATCHES "^(m|pthread|dl|rt)$")
        list(APPEND codec_libraries "${library}")
      else()
        find_library(archive_${library} NAMES "${library}" HINTS ${${module}_STATIC_LIBRARY_DIRS} REQUIRED)
        list(APPEND codec_libraries "${archive_${library}}")
      endif()
    endforeach()
  endforeach()
  target_include_directories(raw2dng SYSTEM PRIVATE ${TIFF_INCLUDE_DIRS})
  target_link_options(raw2dng PRIVATE -static-libstdc++ -static-libgcc)
else()
  set(codec_libraries PkgConfig::TIFF PkgConfig::JXL)
endif()
target_link_libraries(raw2dng PRIVATE
  raw2dng_dngsdk exiv2lib ${raw_library} ${codec_libraries} ${HWY_LIBRARY}
  JPEG::JPEG ZLIB::ZLIB Threads::Threads ${CMAKE_DL_LIBS})

if(MINGW)
  enable_language(RC)
  target_sources(raw2dng PRIVATE src/raw2dng.rc)
  set_source_files_properties(src/raw2dng.rc PROPERTIES OBJECT_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/raw2dng.manifest")
  target_link_options(raw2dng PRIVATE -municode)
  target_link_libraries(raw2dng PRIVATE ole32)
endif()

install(TARGETS raw2dng RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
