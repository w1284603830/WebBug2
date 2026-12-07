cmake_minimum_required(VERSION 3.24)
# WebBug2: the Spider-Man 2 (Xbox, World) PC port and its Simplified Chinese translation.
#   port/   the loader (sm2.exe, sm2rt.dll) and the launcher (SM2Launcher.exe), GPL-2.0
#   l10n/   the translation, its build pipeline (Python) and the language patch players apply
project(WebBug2 LANGUAGES NONE)

option(SM2_WERROR "Treat compiler warnings as errors (CI)" OFF)

add_subdirectory(port/loader)
