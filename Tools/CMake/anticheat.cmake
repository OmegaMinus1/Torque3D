#-----------------------------------------------------------------------------
# Anti-cheat transport: fetch the prebuilt library at configure time.
#
# The anti-cheat IMPLEMENTATION source is NOT in this repository. It lives in a
# separate private tree and is compiled there into a static library; this repo
# contains only the opaque public header (core/crypto/anticheatSession.h, the
# engine's single include) and this glue. We fetch the prebuilt library, verify
# it against a pinned checksum, and expose it as an imported target the engine
# links. No binary is committed to git.
#
# Included from Engine/source/CMakeLists.txt only when TORQUE_ANTICHEAT is ON.
#-----------------------------------------------------------------------------

set(TORQUE_ANTICHEAT_ARTIFACT_URI
    "C:/T3D-Handoff/anticheat-private/artifacts/anticheat.lib"
    CACHE STRING "Location of the prebuilt anti-cheat library: a local path, or an http(s)/file URL. Defaults to the local private tree; TODO: point at a real remote artifact host.")

set(TORQUE_ANTICHEAT_ARTIFACT_SHA256
    "8e659c6a95a6adab8cbc26434725fc13f047aad9a73b61bd54f985b063cfbba3"
    CACHE STRING "SHA-256 the fetched anti-cheat library must match (regenerate whenever the private lib is rebuilt).")

set(_ac_dir "${CMAKE_BINARY_DIR}/anticheat")
set(_ac_lib "${_ac_dir}/anticheat.lib")
file(MAKE_DIRECTORY "${_ac_dir}")

if(TORQUE_ANTICHEAT_ARTIFACT_URI MATCHES "^(https?|file)://")
   # Remote / URL artifact: download with the hash enforced inline.
   message(STATUS "Anti-cheat: fetching prebuilt library from ${TORQUE_ANTICHEAT_ARTIFACT_URI}")
   file(DOWNLOAD "${TORQUE_ANTICHEAT_ARTIFACT_URI}" "${_ac_lib}"
        EXPECTED_HASH SHA256=${TORQUE_ANTICHEAT_ARTIFACT_SHA256}
        STATUS _ac_status)
   list(GET _ac_status 0 _ac_code)
   if(NOT _ac_code EQUAL 0)
      message(FATAL_ERROR "Anti-cheat: failed to fetch ${TORQUE_ANTICHEAT_ARTIFACT_URI}: ${_ac_status}")
   endif()
else()
   # Local path artifact: verify the checksum ourselves, then stage a copy.
   if(NOT EXISTS "${TORQUE_ANTICHEAT_ARTIFACT_URI}")
      message(FATAL_ERROR "Anti-cheat: prebuilt library not found at ${TORQUE_ANTICHEAT_ARTIFACT_URI}\n"
                          "Build the private anticheat tree, or set -DTORQUE_ANTICHEAT_ARTIFACT_URI=<path-or-url>.")
   endif()
   file(SHA256 "${TORQUE_ANTICHEAT_ARTIFACT_URI}" _ac_actual)
   if(NOT _ac_actual STREQUAL "${TORQUE_ANTICHEAT_ARTIFACT_SHA256}")
      message(FATAL_ERROR "Anti-cheat: artifact checksum mismatch.\n"
                          "  expected ${TORQUE_ANTICHEAT_ARTIFACT_SHA256}\n"
                          "  actual   ${_ac_actual}\n"
                          "Regenerate TORQUE_ANTICHEAT_ARTIFACT_SHA256 after rebuilding the private lib, or point the URI at the matching artifact.")
   endif()
   message(STATUS "Anti-cheat: using prebuilt library ${TORQUE_ANTICHEAT_ARTIFACT_URI} (sha256 ok)")
   file(COPY "${TORQUE_ANTICHEAT_ARTIFACT_URI}" DESTINATION "${_ac_dir}")
endif()

add_library(anticheat::anticheat STATIC IMPORTED GLOBAL)
set_target_properties(anticheat::anticheat PROPERTIES IMPORTED_LOCATION "${_ac_lib}")
