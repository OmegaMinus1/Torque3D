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

# Which release and which per-platform asset to fetch. Each platform is pinned
# to the release its lib was last built for; a release's libs share one set of
# secrets, so clients and servers can only connect within one release.
set(TORQUE_ANTICHEAT_RELEASE_REPO "OmegaMinus1/Torque"
    CACHE STRING "owner/name of the PRIVATE repo hosting the anti-cheat lib release.")

if(WIN32)
   set(_ac_tag    "anticheat-lib-v2")
   set(_ac_asset  "anticheat-windows-x64.lib")
   set(_ac_sha    "13a68b12f089a856cc9bc0b95e3d329e89c77d897c6250be6d4d0aca453b5ec3")
elseif(APPLE)
   set(_ac_tag    "anticheat-lib-v3")
   set(_ac_asset  "libanticheat-macos-arm64.a")
   set(_ac_sha    "39b7d52063747db7cd7ba0a5d18c15de3e0b483b1e4f4a8339ed0be8553186e0")
else() # Linux x64
   set(_ac_tag    "anticheat-lib-v3")
   set(_ac_asset  "libanticheat-linux-x64.a")
   set(_ac_sha    "906ae129ff692316535b8fa6b671eb315f798c1fd628ad2bd57272edb967ca73")
endif()
set(TORQUE_ANTICHEAT_RELEASE_TAG "${_ac_tag}"
    CACHE STRING "Release tag that carries the prebuilt anti-cheat library assets.")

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
      # No gh: use a bearer token (GH_TOKEN/GITHUB_TOKEN) + curl. A private
      # release's browser download URL does not accept token auth and its
      # bytes are served via a redirect to a signed URL on another host that
      # rejects a forwarded Authorization header -- and CMake's file(DOWNLOAD)
      # cannot drop the header across that hop. So resolve the asset's API URL
      # from the release metadata (api.github.com, no redirect -> file(DOWNLOAD)
      # with auth is fine), then fetch the bytes with curl, which strips the
      # auth header on the cross-host redirect by default.
      set(_ac_token "$ENV{GH_TOKEN}")
      if(_ac_token STREQUAL "")
         set(_ac_token "$ENV{GITHUB_TOKEN}")
      endif()
      find_program(_ac_curl curl)
      if(_ac_token STREQUAL "" OR NOT _ac_curl)
         message(FATAL_ERROR
            "Anti-cheat: the library is a PRIVATE release asset and needs auth.\n"
            "Either install the GitHub CLI and run `gh auth login`, or install "
            "curl AND set GH_TOKEN (a token with read access to "
            "${TORQUE_ANTICHEAT_RELEASE_REPO}).\n  asset: ${_ac_asset}")
      endif()
      message(STATUS "Anti-cheat: resolving ${_ac_asset} from release metadata (token)")
      file(DOWNLOAD
           "https://api.github.com/repos/${TORQUE_ANTICHEAT_RELEASE_REPO}/releases/tags/${TORQUE_ANTICHEAT_RELEASE_TAG}"
           "${_ac_dir}/_ac_release.json"
           HTTPHEADER "Authorization: Bearer ${_ac_token}"
           HTTPHEADER "Accept: application/vnd.github+json"
           STATUS _ac_status)
      list(GET _ac_status 0 _ac_code)
      if(NOT _ac_code EQUAL 0)
         message(FATAL_ERROR "Anti-cheat: release metadata fetch failed: ${_ac_status}")
      endif()
      file(READ "${_ac_dir}/_ac_release.json" _ac_json)
      file(REMOVE "${_ac_dir}/_ac_release.json")
      string(JSON _ac_na ERROR_VARIABLE _ac_je LENGTH "${_ac_json}" assets)
      set(_ac_asset_url "")
      if(_ac_na AND _ac_na GREATER 0)
         math(EXPR _ac_last "${_ac_na} - 1")
         foreach(_i RANGE 0 ${_ac_last})
            string(JSON _ac_nm GET "${_ac_json}" assets ${_i} name)
            if(_ac_nm STREQUAL "${_ac_asset}")
               string(JSON _ac_asset_url GET "${_ac_json}" assets ${_i} url)
            endif()
         endforeach()
      endif()
      if(_ac_asset_url STREQUAL "")
         message(FATAL_ERROR "Anti-cheat: asset ${_ac_asset} not found in release ${TORQUE_ANTICHEAT_RELEASE_TAG}.")
      endif()
      # Headers in a transient curl config file so the token never lands in the
      # process argument list.
      file(WRITE "${_ac_dir}/_ac_curlrc"
           "header = \"Authorization: Bearer ${_ac_token}\"\nheader = \"Accept: application/octet-stream\"\n")
      message(STATUS "Anti-cheat: downloading ${_ac_asset} via curl (token)")
      execute_process(
         COMMAND "${_ac_curl}" -sSL --fail -K "${_ac_dir}/_ac_curlrc"
                 "${_ac_asset_url}" -o "${_ac_lib}"
         RESULT_VARIABLE _ac_rc ERROR_VARIABLE _ac_err)
      file(REMOVE "${_ac_dir}/_ac_curlrc")
      if(NOT _ac_rc EQUAL 0)
         message(FATAL_ERROR "Anti-cheat: curl token download failed (rc=${_ac_rc}).\n${_ac_err}")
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
