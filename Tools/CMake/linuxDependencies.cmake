# Checks, before anything is configured or downloaded, for the system
# packages a Linux build needs, and stops naming the ones missing for apt,
# dnf and pacman, rather than failing later deep inside SDL, OpenAL or
# vcpkg. Packages that only add features (Wayland, PipeWire...) are named in
# a warning. Set TORQUE_SKIP_DEPENDENCY_CHECK to skip it.
#
# Each entry: a pkg-config module or a program ("program:<name>"), what it
# is for, then the package for apt (Debian, Ubuntu), dnf (Fedora) and pacman
# (Arch), separated by "|".

option(TORQUE_SKIP_DEPENDENCY_CHECK "Skip the check for the system packages a Linux build needs" OFF)
mark_as_advanced(TORQUE_SKIP_DEPENDENCY_CHECK)
if(TORQUE_SKIP_DEPENDENCY_CHECK)
    return()
endif()

set(_torqueRequired
    "program:git|vcpkg and the build version|git|git|git"
    "program:curl|vcpkg downloads|curl|curl|curl"
    "program:zip|vcpkg|zip|zip|zip"
    "program:unzip|vcpkg|unzip|unzip|unzip"
    "program:tar|vcpkg|tar|tar|tar"
    "freetype2|fonts|libfreetype-dev|freetype-devel|freetype2"
    "x11|windows (X11)|libx11-dev|libX11-devel|libx11"
    "xext|windows (X11)|libxext-dev|libXext-devel|libxext"
    "fontconfig|fonts|libfontconfig-dev|fontconfig-devel|fontconfig"
    "alsa|sound (OpenAL)|libasound2-dev|alsa-lib-devel|alsa-lib"
)
# The file dialogs use GTK 3 unless they're set to run Zenity.
if(NOT TORQUE_USE_ZENITY)
    list(APPEND _torqueRequired "gtk+-3.0|file dialogs (or set TORQUE_USE_ZENITY)|libgtk-3-dev|gtk3-devel|gtk3")
endif()

set(_torqueRecommended
    "wayland-client|Wayland windows|libwayland-dev|wayland-devel|wayland"
    "wayland-egl|Wayland windows|libwayland-dev|wayland-devel|wayland"
    "xkbcommon|Wayland keyboard input|libxkbcommon-dev|libxkbcommon-devel|libxkbcommon"
    "wayland-protocols|Wayland windows|wayland-protocols|wayland-protocols-devel|wayland-protocols"
    "xrandr|display modes (X11)|libxrandr-dev|libXrandr-devel|libxrandr"
    "xcursor|mouse cursors (X11)|libxcursor-dev|libXcursor-devel|libxcursor"
    "xi|raw mouse input (X11)|libxi-dev|libXi-devel|libxi"
    "xinerama|several monitors (X11)|libxinerama-dev|libXinerama-devel|libxinerama"
    "xscrnsaver|screensaver inhibition (X11)|libxss-dev|libXScrnSaver-devel|libxss"
    "libpipewire-0.3|sound through PipeWire|libpipewire-0.3-dev|pipewire-devel|pipewire"
    "libpulse|sound through PulseAudio|libpulse-dev|pulseaudio-libs-devel|libpulse"
    "dbus-1|desktop integration|libdbus-1-dev|dbus-devel|dbus"
    "libudev|controller hot plugging|libudev-dev|systemd-devel|systemd-libs"
)

find_program(TORQUE_PKG_CONFIG NAMES pkg-config pkgconf)
mark_as_advanced(TORQUE_PKG_CONFIG)
if(NOT TORQUE_PKG_CONFIG)
    message(FATAL_ERROR "Torque3D needs pkg-config to find its Linux dependencies. Install it, then configure again:\n"
        "  Debian/Ubuntu:  sudo apt install pkg-config\n"
        "  Fedora:         sudo dnf install pkgconf-pkg-config\n"
        "  Arch:           sudo pacman -S pkgconf\n"
        "(TORQUE_SKIP_DEPENDENCY_CHECK=ON skips this check.)")
endif()

# Of the entries in the list named _entries, the missing ones: a line each
# in <_out>_LINES, their packages in <_out>_APT, <_out>_DNF and <_out>_PACMAN.
function(_torqueCheckEntries _entries _out)
    set(_lines "")
    set(_apt "")
    set(_dnf "")
    set(_pacman "")
    foreach(_entry ${${_entries}})
        string(REPLACE "|" ";" _fields "${_entry}")
        list(GET _fields 0 _what)
        list(GET _fields 1 _for)
        list(GET _fields 2 _aptPkg)
        list(GET _fields 3 _dnfPkg)
        list(GET _fields 4 _pacmanPkg)
        if(_what MATCHES "^program:(.*)")
            set(_name "${CMAKE_MATCH_1}")
            find_program(_torqueFound_${_name} ${_name})
            set(_found ${_torqueFound_${_name}})
            unset(_torqueFound_${_name} CACHE)
        else()
            set(_name "${_what}")
            execute_process(COMMAND "${TORQUE_PKG_CONFIG}" --exists "${_name}" RESULT_VARIABLE _rc)
            if(_rc EQUAL 0)
                set(_found TRUE)
            else()
                set(_found FALSE)
            endif()
        endif()
        if(NOT _found)
            string(APPEND _lines "  ${_name}: ${_for}\n")
            list(APPEND _apt ${_aptPkg})
            list(APPEND _dnf ${_dnfPkg})
            list(APPEND _pacman ${_pacmanPkg})
        endif()
    endforeach()
    foreach(_list _apt _dnf _pacman)
        list(REMOVE_DUPLICATES ${_list})
        string(REPLACE ";" " " ${_list} "${${_list}}")
    endforeach()
    set(${_out}_LINES "${_lines}" PARENT_SCOPE)
    set(${_out}_APT "${_apt}" PARENT_SCOPE)
    set(${_out}_DNF "${_dnf}" PARENT_SCOPE)
    set(${_out}_PACMAN "${_pacman}" PARENT_SCOPE)
endfunction()

_torqueCheckEntries(_torqueRecommended _torqueOptional)
if(_torqueOptional_LINES)
    message(WARNING "These optional Linux packages are missing; Torque3D builds without what they add:\n"
        "${_torqueOptional_LINES}"
        "To build with it, install them and configure again in a new build folder:\n"
        "  Debian/Ubuntu:  sudo apt install ${_torqueOptional_APT}\n"
        "  Fedora:         sudo dnf install ${_torqueOptional_DNF}\n"
        "  Arch:           sudo pacman -S ${_torqueOptional_PACMAN}")
endif()

_torqueCheckEntries(_torqueRequired _torqueMissing)
if(_torqueMissing_LINES)
    message(FATAL_ERROR "Torque3D needs these Linux packages, which are missing:\n"
        "${_torqueMissing_LINES}"
        "Install them, then configure again:\n"
        "  Debian/Ubuntu:  sudo apt install ${_torqueMissing_APT}\n"
        "  Fedora:         sudo dnf install ${_torqueMissing_DNF}\n"
        "  Arch:           sudo pacman -S ${_torqueMissing_PACMAN}\n"
        "plus a C++17 compiler, CMake 3.21 or later and Ninja or make "
        "(Debian/Ubuntu: build-essential cmake ninja-build).\n"
        "(TORQUE_SKIP_DEPENDENCY_CHECK=ON skips this check.)")
endif()
