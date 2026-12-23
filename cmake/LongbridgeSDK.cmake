# Provides Longbridge::cpp, the prebuilt Longbridge C++ SDK, from the user's cache.
# Upstream ships every platform in one 600 MB archive, so the first configure
# downloads it once and keeps only the headers and the two Linux x86_64 libraries.
# LONGBRIDGE_SDK_DIR in the environment points at another include/ + lib/ instead.
set(LONGBRIDGE_SDK_VERSION 5.8.0)
set(LONGBRIDGE_SDK_SHA256 82b46c474578e39ac512765729c27681ef01d73be266e5edac8da1dc0b3e64c8)
set(LONGBRIDGE_SDK_URL
  https://static.lbctrl.com/openapi-sdk/openapi-cpp-sdk-${LONGBRIDGE_SDK_VERSION}.tar.gz)

if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux" OR NOT CMAKE_SYSTEM_PROCESSOR STREQUAL "x86_64")
  message(FATAL_ERROR "The Longbridge SDK is only set up for Linux x86_64")
endif()

function(longbridge_sdk_download dir)
  # Unpacked beside the final place and renamed last, so an interrupted
  # download never looks like a finished one.
  set(tmp "${dir}.tmp")
  file(REMOVE_RECURSE "${tmp}")
  file(MAKE_DIRECTORY "${tmp}/lib")
  message(NOTICE "Downloading Longbridge SDK ${LONGBRIDGE_SDK_VERSION} (about 600 MB, once)")
  file(DOWNLOAD "${LONGBRIDGE_SDK_URL}" "${tmp}/sdk.tar.gz"
    TLS_VERIFY ON INACTIVITY_TIMEOUT 60 STATUS status)
  list(GET status 0 code)
  if(NOT code EQUAL 0)
    file(REMOVE_RECURSE "${tmp}")
    message(FATAL_ERROR "Longbridge SDK download failed: ${status}")
  endif()
  # Checked here because EXPECTED_HASH would leave the bad archive behind.
  file(SHA256 "${tmp}/sdk.tar.gz" hash)
  if(NOT hash STREQUAL LONGBRIDGE_SDK_SHA256)
    file(REMOVE_RECURSE "${tmp}")
    message(FATAL_ERROR "Longbridge SDK download has the wrong SHA256: ${hash}")
  endif()
  set(libs sdk/libs/x86_64_linux/release)
  file(ARCHIVE_EXTRACT INPUT "${tmp}/sdk.tar.gz" DESTINATION "${tmp}"
    PATTERNS "*sdk/include/*" "*${libs}/liblongbridge_c.so" "*${libs}/liblongbridge_cpp.so")
  file(RENAME "${tmp}/sdk/include" "${tmp}/include")
  foreach(name c cpp)
    file(RENAME "${tmp}/${libs}/liblongbridge_${name}.so" "${tmp}/lib/liblongbridge_${name}.so")
  endforeach()
  file(REMOVE_RECURSE "${tmp}/sdk" "${tmp}/sdk.tar.gz" "${dir}")
  file(RENAME "${tmp}" "${dir}")
endfunction()

if(DEFINED ENV{LONGBRIDGE_SDK_DIR})
  set(LONGBRIDGE_SDK_ROOT "$ENV{LONGBRIDGE_SDK_DIR}")
else()
  set(LONGBRIDGE_SDK_ROOT "$ENV{HOME}/.cache/omatick/longbridge-sdk-${LONGBRIDGE_SDK_VERSION}")
  if(NOT EXISTS "${LONGBRIDGE_SDK_ROOT}")
    longbridge_sdk_download("${LONGBRIDGE_SDK_ROOT}")
  endif()
endif()

set(LONGBRIDGE_SDK_LIBRARIES
  "${LONGBRIDGE_SDK_ROOT}/lib/liblongbridge_c.so"
  "${LONGBRIDGE_SDK_ROOT}/lib/liblongbridge_cpp.so")
foreach(file "${LONGBRIDGE_SDK_ROOT}/include/longbridge.hpp" ${LONGBRIDGE_SDK_LIBRARIES})
  if(NOT EXISTS "${file}")
    message(FATAL_ERROR "The Longbridge SDK is incomplete, ${file} is missing. Remove ${LONGBRIDGE_SDK_ROOT} to download it again, or fix LONGBRIDGE_SDK_DIR.")
  endif()
endforeach()

# Without a soname the linker would record this library's absolute path.
add_library(Longbridge::c SHARED IMPORTED)
set_target_properties(Longbridge::c PROPERTIES
  IMPORTED_NO_SONAME TRUE
  IMPORTED_LOCATION "${LONGBRIDGE_SDK_ROOT}/lib/liblongbridge_c.so")

# An imported target's headers are SYSTEM, so our warnings stay off them.
add_library(Longbridge::cpp SHARED IMPORTED)
set_target_properties(Longbridge::cpp PROPERTIES
  IMPORTED_LOCATION "${LONGBRIDGE_SDK_ROOT}/lib/liblongbridge_cpp.so"
  INTERFACE_INCLUDE_DIRECTORIES "${LONGBRIDGE_SDK_ROOT}/include"
  INTERFACE_LINK_LIBRARIES Longbridge::c)
# liblongbridge_cpp.so carries a RUNPATH from upstream's CI machine, which hides
# our rpath when it looks for liblongbridge_c.so. So the binary must need both
# libraries itself, even when a packager's LDFLAGS say --as-needed.
target_link_options(Longbridge::cpp INTERFACE -Wl,--no-as-needed)
