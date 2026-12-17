#-----------------------------------------------------------------------------
# Anti-cheat transport: fetch the prebuilt library at configure time.
#
# The anti-cheat IMPLEMENTATION source is NOT in this repository. It lives in a
# separate PRIVATE tree and is compiled there into a static library; this repo
# contains only the opaque public header (core/crypto/anticheatSession.h, the
# engine's single include) and this glue. We fetch the prebuilt library, verify
# it against a pinned checksum, and expose it as an imported target the engine
# links. No binary is committed to git.
#
# The library ships as a release asset on the PRIVATE repo, so the download is
# authenticated: a developer either has the GitHub CLI logged in (`gh auth
# login`) or exports GH_TOKEN/GITHUB_TOKEN. The URL and checksum below are
# public-safe; the asset itself is not downloadable without that auth.
#
# Private-tree developers who already have the .lib locally can skip the
# download entirely with -DTORQUE_ANTICHEAT_ARTIFACT_URI=<local path>.
#
# Included from Engine/source/CMakeLists.txt only when TORQUE_ANTICHEAT is ON.
#-----------------------------------------------------------------------------

# Which release and which per-platform asset to fetch.
set(TORQUE_ANTICHEAT_RELEASE_REPO "OmegaMinus1/Torque"
    CACHE STRING "owner/name of the PRIVATE repo hosting the anti-cheat lib release.")
set(TORQUE_ANTICHEAT_RELEASE_TAG "anticheat-lib-v1"
    CACHE STRING "Release tag that carries the prebuilt anti-cheat library assets.")

# Per-platform asset + pinned checksum. Only the Windows x64 lib is published
# today; Linux/macOS are built from their own toolchains later (see TODO) and
# their assets/hashes get filled in then.
if(WIN32)
   set(_ac_asset  "anticheat-windows-x64.lib")
   set(_ac_sha    "8e659c6a95a6adab8cbc26434725fc13f047aad9a73b61bd54f985b063cfbba3")
elseif(APPLE)
   set(_ac_asset  "libanticheat-macos-x64.a")   # TODO: build from a macOS env, then pin
   set(_ac_sha    "")
else() # Linux / other UNIX
   set(_ac_asset  "libanticheat-linux-x64.a")    # TODO: build from a Linux env, then pin
   set(_ac_sha    "")
endif()

set(TORQUE_ANTICHEAT_ARTIFACT_URI
    "https://github.com/${TORQUE_ANTICHEAT_RELEASE_REPO}/releases/download/${TORQUE_ANTICHEAT_RELEASE_TAG}/${_ac_asset}"
    CACHE STRING "Location of the prebuilt anti-cheat library: a private GitHub release asset URL (authenticated), a plain http(s)/file URL, or a local path. Override with a local path for private-tree builds.")

set(TORQUE_ANTICHEAT_ARTIFACT_SHA256
    "${_ac_sha}"
    CACHE STRING "SHA-256 the fetched anti-cheat library must match (regenerate whenever the private lib is rebuilt).")

if(TORQUE_ANTICHEAT_ARTIFACT_SHA256 STREQUAL "")
   message(FATAL_ERROR
      "Anti-cheat: no prebuilt library is published for this platform yet "
      "(asset '${_ac_asset}').\n"
      "Build it from the private anticheat tree and point "
      "-DTORQUE_ANTICHEAT_ARTIFACT_URI=<path-or-url> and "
      "-DTORQUE_ANTICHEAT_ARTIFACT_SHA256=<hash> at it, or disable TORQUE_ANTICHEAT.")
endif()

set(_ac_dir "${CMAKE_BINARY_DIR}/anticheat")
file(MAKE_DIRECTORY "${_ac_dir}")

# Resolve the artifact into _ac_lib, by one of three routes.
if(TORQUE_ANTICHEAT_ARTIFACT_URI MATCHES "^https://github\\.com/.+/releases/download/")
   # --- Private GitHub release asset: authenticated fetch ---------------------
   set(_ac_lib "${_ac_dir}/${_ac_asset}")
   find_program(_ac_gh gh)
   if(_ac_gh)
      message(STATUS "Anti-cheat: downloading ${_ac_asset} from release "
                     "${TORQUE_ANTICHEAT_RELEASE_TAG} via gh (authenticated)")
      execute_process(
         COMMAND "${_ac_gh}" release download "${TORQUE_ANTICHEAT_RELEASE_TAG}"
                 --repo "${TORQUE_ANTICHEAT_RELEASE_REPO}"
                 --pattern "${_ac_asset}" --dir "${_ac_dir}" --clobber
         RESULT_VARIABLE _ac_rc ERROR_VARIABLE _ac_err)
      if(NOT _ac_rc EQUAL 0)
         message(FATAL_ERROR
            "Anti-cheat: `gh release download` failed (rc=${_ac_rc}).\n${_ac_err}\n"
            "Run `gh auth login` for an account with access to "
            "${TORQUE_ANTICHEAT_RELEASE_REPO}, or set GH_TOKEN.")
      endif()
   else()
      # No gh: fall back to a bearer token from the environment.
      set(_ac_token "$ENV{GH_TOKEN}")
      if(_ac_token STREQUAL "")
         set(_ac_token "$ENV{GITHUB_TOKEN}")
      endif()
      if(_ac_token STREQUAL "")
         message(FATAL_ERROR
            "Anti-cheat: the library is a PRIVATE release asset and needs auth.\n"
            "Install the GitHub CLI and run `gh auth login`, or set GH_TOKEN "
            "(a token with read access to ${TORQUE_ANTICHEAT_RELEASE_REPO}).\n"
            "  asset: ${TORQUE_ANTICHEAT_ARTIFACT_URI}")
      endif()
      message(STATUS "Anti-cheat: downloading ${_ac_asset} via token (GH_TOKEN)")
      file(DOWNLOAD "${TORQUE_ANTICHEAT_ARTIFACT_URI}" "${_ac_lib}"
           HTTPHEADER "Authorization: Bearer ${_ac_token}"
           HTTPHEADER "Accept: application/octet-stream"
           STATUS _ac_status)
      list(GET _ac_status 0 _ac_code)
      if(NOT _ac_code EQUAL 0)
         message(FATAL_ERROR "Anti-cheat: token download failed: ${_ac_status}")
      endif()
   endif()
   # gh/token paths don't enforce the hash during transfer -> verify now.
   file(SHA256 "${_ac_lib}" _ac_actual)
   if(NOT _ac_actual STREQUAL "${TORQUE_ANTICHEAT_ARTIFACT_SHA256}")
      message(FATAL_ERROR "Anti-cheat: artifact checksum mismatch.\n"
                          "  expected ${TORQUE_ANTICHEAT_ARTIFACT_SHA256}\n"
                          "  actual   ${_ac_actual}")
   endif()
   message(STATUS "Anti-cheat: fetched ${_ac_asset} (sha256 ok)")

elseif(TORQUE_ANTICHEAT_ARTIFACT_URI MATCHES "^(https?|file)://")
   # --- Plain URL: download with the hash enforced inline ---------------------
   set(_ac_lib "${_ac_dir}/${_ac_asset}")
   message(STATUS "Anti-cheat: fetching prebuilt library from ${TORQUE_ANTICHEAT_ARTIFACT_URI}")
   file(DOWNLOAD "${TORQUE_ANTICHEAT_ARTIFACT_URI}" "${_ac_lib}"
        EXPECTED_HASH SHA256=${TORQUE_ANTICHEAT_ARTIFACT_SHA256}
        STATUS _ac_status)
   list(GET _ac_status 0 _ac_code)
   if(NOT _ac_code EQUAL 0)
      message(FATAL_ERROR "Anti-cheat: failed to fetch ${TORQUE_ANTICHEAT_ARTIFACT_URI}: ${_ac_status}")
   endif()

else()
   # --- Local path artifact: verify the checksum ourselves, then stage a copy -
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
   get_filename_component(_ac_base "${TORQUE_ANTICHEAT_ARTIFACT_URI}" NAME)
   set(_ac_lib "${_ac_dir}/${_ac_base}")
   message(STATUS "Anti-cheat: using prebuilt library ${TORQUE_ANTICHEAT_ARTIFACT_URI} (sha256 ok)")
   file(COPY "${TORQUE_ANTICHEAT_ARTIFACT_URI}" DESTINATION "${_ac_dir}")
endif()

add_library(anticheat::anticheat STATIC IMPORTED GLOBAL)
set_target_properties(anticheat::anticheat PROPERTIES IMPORTED_LOCATION "${_ac_lib}")
