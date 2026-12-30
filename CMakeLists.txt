cmake_minimum_required (VERSION 3.14)

file(READ "${CMAKE_CURRENT_SOURCE_DIR}/WinuxVersion.txt" WINUX_VERSION)
string(STRIP "${WINUX_VERSION}" WINUX_VERSION)
if(NOT WINUX_VERSION MATCHES "^[0-9]+\\.[0-9]+\\.[0-9]+$")
  message(FATAL_ERROR "WinuxVersion.txt must contain a semantic version")
endif()

project ("Winux" VERSION "${WINUX_VERSION}")

include(FetchContent)

if(WIN32)
  set(WINUX_PLATFORM "Windows")
  if(NOT DEFINED VCPKG_TARGET_TRIPLET)
    set(VCPKG_TARGET_TRIPLET "x64-windows-static-md")
  endif()
elseif(UNIX)
  set(WINUX_PLATFORM "Linux")
  if(NOT DEFINED VCPKG_TARGET_TRIPLET)
    set(VCPKG_TARGET_TRIPLET "x64-linux")
  endif()
else()
  message(FATAL_ERROR "Unsupported Winux platform: ${CMAKE_SYSTEM_NAME}")
endif()

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
  option(WINUX_BOOTSTRAP_VCPKG
    "Privately bootstrap the pinned vcpkg revision when dependencies are missing"
    ON)
elseif(NOT DEFINED WINUX_BOOTSTRAP_VCPKG)
  set(WINUX_BOOTSTRAP_VCPKG ON)
endif()

if(DEFINED WINUX_VCPKG_INSTALLED_DIR AND NOT WINUX_VCPKG_INSTALLED_DIR STREQUAL "")
  set(_WINUX_VCPKG_INSTALLED_DIR "${WINUX_VCPKG_INSTALLED_DIR}")
else()
  set(_WINUX_VCPKG_INSTALLED_DIR
    "${CMAKE_CURRENT_BINARY_DIR}/_deps/winux-vcpkg-installed")
endif()
set(WINUX_VCPKG_PREFIX "${_WINUX_VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}")

if(NOT EXISTS "${WINUX_VCPKG_PREFIX}/share/mbedtls/MbedTLSConfig.cmake" OR
   NOT EXISTS "${WINUX_VCPKG_PREFIX}/share/curl/CURLConfig.cmake" OR
   NOT EXISTS "${WINUX_VCPKG_PREFIX}/share/ixwebsocket/ixwebsocket-config.cmake" OR
   NOT EXISTS "${WINUX_VCPKG_PREFIX}/share/zlib/ZLIBConfig.cmake")
  if(NOT WINUX_BOOTSTRAP_VCPKG)
    message(FATAL_ERROR
      "Winux dependencies for '${VCPKG_TARGET_TRIPLET}' are missing from "
      "'${_WINUX_VCPKG_INSTALLED_DIR}'. Enable WINUX_BOOTSTRAP_VCPKG or "
      "provide WINUX_VCPKG_INSTALLED_DIR with the required packages.")
  endif()

  file(READ "${CMAKE_CURRENT_SOURCE_DIR}/vcpkg.json" _WINUX_VCPKG_MANIFEST)
  string(REGEX MATCH
    "\"builtin-baseline\"[ \t\r\n]*:[ \t\r\n]*\"([0-9a-fA-F]+)\""
    _WINUX_VCPKG_BASELINE_MATCH "${_WINUX_VCPKG_MANIFEST}")
  set(_WINUX_VCPKG_BASELINE "${CMAKE_MATCH_1}")
  string(LENGTH "${_WINUX_VCPKG_BASELINE}" _WINUX_VCPKG_BASELINE_LENGTH)
  if(NOT _WINUX_VCPKG_BASELINE_LENGTH EQUAL 40)
    message(FATAL_ERROR "vcpkg.json must define a 40-character builtin-baseline")
  endif()

  message(STATUS
    "Bootstrapping pinned vcpkg and installing Winux dependencies for "
    "'${VCPKG_TARGET_TRIPLET}'")
  FetchContent_Declare(winux_vcpkg
    GIT_REPOSITORY https://github.com/microsoft/vcpkg.git
    GIT_TAG "${_WINUX_VCPKG_BASELINE}"
    GIT_PROGRESS FALSE
  )
  FetchContent_MakeAvailable(winux_vcpkg)

  if(CMAKE_HOST_WIN32)
    set(_WINUX_VCPKG_BOOTSTRAP_COMMAND
      "${winux_vcpkg_SOURCE_DIR}/bootstrap-vcpkg.bat" -disableMetrics)
    set(_WINUX_VCPKG_EXECUTABLE "${winux_vcpkg_SOURCE_DIR}/vcpkg.exe")
  else()
    set(_WINUX_VCPKG_BOOTSTRAP_COMMAND
      "${winux_vcpkg_SOURCE_DIR}/bootstrap-vcpkg.sh" -disableMetrics)
    set(_WINUX_VCPKG_EXECUTABLE "${winux_vcpkg_SOURCE_DIR}/vcpkg")
  endif()

  execute_process(
    COMMAND ${_WINUX_VCPKG_BOOTSTRAP_COMMAND}
    WORKING_DIRECTORY "${winux_vcpkg_SOURCE_DIR}"
    RESULT_VARIABLE _WINUX_VCPKG_BOOTSTRAP_RESULT
    OUTPUT_VARIABLE _WINUX_VCPKG_BOOTSTRAP_OUTPUT
    ERROR_VARIABLE _WINUX_VCPKG_BOOTSTRAP_ERROR
  )
  if(NOT _WINUX_VCPKG_BOOTSTRAP_RESULT EQUAL 0)
    message(FATAL_ERROR
      "vcpkg bootstrap failed (exit code ${_WINUX_VCPKG_BOOTSTRAP_RESULT}): "
      "${_WINUX_VCPKG_BOOTSTRAP_OUTPUT}${_WINUX_VCPKG_BOOTSTRAP_ERROR}")
  endif()

  execute_process(
    COMMAND "${CMAKE_COMMAND}" -E env
      "VCPKG_ROOT=${winux_vcpkg_SOURCE_DIR}"
      "VCPKG_DISABLE_METRICS=1"
      "${_WINUX_VCPKG_EXECUTABLE}" install
      --triplet "${VCPKG_TARGET_TRIPLET}"
      --x-install-root "${_WINUX_VCPKG_INSTALLED_DIR}"
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
    RESULT_VARIABLE _WINUX_VCPKG_RESULT
    OUTPUT_VARIABLE _WINUX_VCPKG_OUTPUT
    ERROR_VARIABLE _WINUX_VCPKG_ERROR
  )
  if(NOT _WINUX_VCPKG_RESULT EQUAL 0)
    message(FATAL_ERROR
      "vcpkg install failed for triplet '${VCPKG_TARGET_TRIPLET}' "
      "(exit code ${_WINUX_VCPKG_RESULT}): "
      "${_WINUX_VCPKG_OUTPUT}${_WINUX_VCPKG_ERROR}")
  endif()
endif()

list(PREPEND CMAKE_PREFIX_PATH "${WINUX_VCPKG_PREFIX}")
set(CMAKE_FIND_PACKAGE_PREFER_CONFIG ON)
find_package(MbedTLS CONFIG REQUIRED
  PATHS "${WINUX_VCPKG_PREFIX}/share/mbedtls"
  NO_DEFAULT_PATH
)
find_package(ZLIB CONFIG REQUIRED
  PATHS "${WINUX_VCPKG_PREFIX}/share/zlib"
  NO_DEFAULT_PATH
)
if(NOT TARGET ZLIB::ZLIB)
  add_library(ZLIB::ZLIB INTERFACE IMPORTED)
  set_property(TARGET ZLIB::ZLIB PROPERTY
    INTERFACE_LINK_LIBRARIES ZLIB::ZLIBSTATIC)
endif()
find_package(CURL CONFIG REQUIRED
  PATHS "${WINUX_VCPKG_PREFIX}/share/curl"
  NO_DEFAULT_PATH
)
find_package(ixwebsocket CONFIG REQUIRED
  PATHS "${WINUX_VCPKG_PREFIX}/share/ixwebsocket"
  NO_DEFAULT_PATH
)
find_package(Threads REQUIRED)

set(WINUX_PLATFORM_LIBRARIES)
if(UNIX AND NOT WIN32)
  find_package(X11 REQUIRED)
  if(NOT X11_Xtst_FOUND)
    message(FATAL_ERROR
      "Linux input automation requires XTest. Install the libxtst-dev package.")
  endif()
  if(NOT X11_Xi_FOUND)
    message(FATAL_ERROR
      "Linux extended mouse button queries require XInput2. Install libxi-dev.")
  endif()
  list(APPEND WINUX_PLATFORM_LIBRARIES X11::X11)
  list(APPEND WINUX_PLATFORM_LIBRARIES X11::Xtst X11::Xi)
endif()

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
  option(WINUX_USE_LOCAL_CUDEV "Use the sibling Cudev checkout" OFF)
elseif(NOT DEFINED WINUX_USE_LOCAL_CUDEV)
  set(WINUX_USE_LOCAL_CUDEV OFF)
endif()
if(WINUX_USE_LOCAL_CUDEV)
  get_filename_component(WINUX_CUDEV_SOURCE_DIR
    "${CMAKE_CURRENT_SOURCE_DIR}/../Cudev" ABSOLUTE)
  if(NOT EXISTS "${WINUX_CUDEV_SOURCE_DIR}/CMakeLists.txt")
    message(FATAL_ERROR
      "WINUX_USE_LOCAL_CUDEV is ON, but no Cudev project was found at ${WINUX_CUDEV_SOURCE_DIR}")
  endif()
  add_subdirectory("${WINUX_CUDEV_SOURCE_DIR}"
    "${CMAKE_CURRENT_BINARY_DIR}/_deps/cudev-build")
else()
  FetchContent_Declare(
    cudev
    URL https://github.com/Past-Horizon/Cudev/archive/refs/tags/v0.1.2.zip
  )
  FetchContent_MakeAvailable(cudev)
  set(WINUX_CUDEV_SOURCE_DIR "${cudev_SOURCE_DIR}")
endif()

function(_winux_add_minizip)
  set(BUILD_SHARED_LIBS OFF)
  set(MZ_COMPAT OFF)
  set(MZ_ZLIB ON)
  set(MZ_BZIP2 OFF)
  set(MZ_LZMA OFF)
  set(MZ_PPMD OFF)
  set(MZ_ZSTD OFF)
  set(MZ_PKCRYPT OFF)
  set(MZ_WZAES OFF)
  set(MZ_OPENSSL OFF)
  set(MZ_LIBBSD OFF)
  set(MZ_ICONV OFF)
  set(MZ_SYMLINK OFF)
  set(MZ_BUILD_TESTS OFF)
  set(MZ_BUILD_UNIT_TESTS OFF)
  set(MZ_BUILD_FUZZ_TESTS OFF)

  if(POLICY CMP0135)
    cmake_policy(SET CMP0135 NEW)
  endif()
  FetchContent_Declare(minizip
    GIT_REPOSITORY https://github.com/zlib-ng/minizip-ng.git
    GIT_TAG 4.2.2
    GIT_SHALLOW TRUE
  )
  FetchContent_MakeAvailable(minizip)
  set(WINUX_MINIZIP_SOURCE_DIR "${minizip_SOURCE_DIR}" PARENT_SCOPE)
endfunction()
_winux_add_minizip()

file(COPY "${WINUX_CUDEV_SOURCE_DIR}/include/Cudev"
  DESTINATION "${CMAKE_CURRENT_BINARY_DIR}/package-include")
configure_file("${WINUX_CUDEV_SOURCE_DIR}/LICENSE"
  "${CMAKE_CURRENT_BINARY_DIR}/Cudev-LICENSE" COPYONLY)
configure_file("${WINUX_MINIZIP_SOURCE_DIR}/LICENSE"
  "${CMAKE_CURRENT_BINARY_DIR}/minizip-LICENSE" COPYONLY)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
  option(WINUX_BUILD_TESTS "Build Winux tests" OFF)
elseif(NOT DEFINED WINUX_BUILD_TESTS)
  set(WINUX_BUILD_TESTS OFF)
endif()

include ("${CMAKE_CURRENT_SOURCE_DIR}/cmake/WinuxSources.cmake")

if (WIN32)
  list(FILTER WINUX_SOURCES EXCLUDE REGEX "[/\\\\]Platform[/\\\\]Linux[/\\\\]")
elseif (UNIX)
  list(FILTER WINUX_SOURCES EXCLUDE REGEX "[/\\\\]Platform[/\\\\]Windows[/\\\\]")
endif()

add_library(Winux STATIC ${WINUX_SOURCES})
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
  set(WINUX_OUTPUT_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/WinuxBuild/${WINUX_PLATFORM}")
else()
  set(WINUX_OUTPUT_ROOT "${CMAKE_CURRENT_BINARY_DIR}/lib")
endif()
set_target_properties(Winux PROPERTIES
  OUTPUT_NAME "Winux.${WINUX_PLATFORM}.$<CONFIG>.${WINUX_VERSION}"
  ARCHIVE_OUTPUT_DIRECTORY "${WINUX_OUTPUT_ROOT}/$<CONFIG>"
)
add_library(Winux::Winux ALIAS Winux)
if(MINGW)
  set_target_properties(Winux PROPERTIES
    PREFIX ""
    SUFFIX ".lib"
  )
endif()
target_include_directories(Winux PUBLIC
  "${CMAKE_CURRENT_SOURCE_DIR}/include"
  "$<BUILD_INTERFACE:${WINUX_CUDEV_SOURCE_DIR}/include>"
)
add_dependencies(Winux Cudev)

target_compile_features(Winux PUBLIC cxx_std_20)
target_link_libraries(Winux PUBLIC Threads::Threads)
if(WINUX_PLATFORM_LIBRARIES)
  target_link_libraries(Winux PUBLIC ${WINUX_PLATFORM_LIBRARIES})
endif()

include(cmake/StaticLibMerge.cmake)
winux_merge_static_libraries(Winux
  MbedTLS::mbedtls
  CURL::libcurl
  ZLIB::ZLIBSTATIC
  ixwebsocket::ixwebsocket
  Cudev
  MINIZIP::minizip
)

if (WIN32 AND MSVC)
  target_link_libraries(Winux PRIVATE Shell32 User32)
elseif(WIN32)
  target_link_libraries(Winux PRIVATE shell32 user32)
endif()

if (WINUX_BUILD_TESTS)
  include(FetchContent)
  FetchContent_Declare(
    googletest
    GIT_REPOSITORY https://github.com/google/googletest.git
    GIT_TAG v1.15.2
  )
  set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)
  FetchContent_MakeAvailable(googletest)

  enable_testing()
  add_executable(WinuxProcessTests
    tests/ProcessTests.cpp
    tests/CryptoTests.cpp
    tests/NetworkTests.cpp
    tests/WebSocketTests.cpp
    tests/FileSystemTests.cpp
    tests/FileWatcherTests.cpp
    tests/MutexTests.cpp
    tests/SystemTests.cpp
    tests/LocaleTests.cpp
    tests/TerminalTests.cpp
    tests/StringUtilsTests.cpp
    tests/MemoryTests.cpp
    tests/ThreadingTests.cpp
    tests/ZipTests.cpp
    tests/ClipboardTests.cpp
    tests/InputTests.cpp
  )

  target_link_libraries(WinuxProcessTests
    PRIVATE
      Winux
      GTest::gtest_main
  )

  target_compile_features(WinuxProcessTests PRIVATE cxx_std_20)

  include(GoogleTest)
  gtest_discover_tests(WinuxProcessTests)
endif()

