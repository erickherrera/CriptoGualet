# -----------------------------------------------------------------------------
# ResetDatabase.cmake
# -----------------------------------------------------------------------------
# Development helper - deletes the local CriptoGualet DEVELOPER database
# (main db plus -wal/-shm sidecar files) so developer builds start from a clean
# slate without ever touching the installed production application database.
#
# Intentionally run ONLY when explicitly requested:
#   cmake --build <build-dir> --target reset-db
#
# The build system must never delete user data as a side effect of configuring
# or building, which is why this is a script + custom target instead of a
# configure-time file(REMOVE).
# -----------------------------------------------------------------------------

if(CMAKE_HOST_SYSTEM_NAME STREQUAL "Windows")
  set(_db_dir "$ENV{LOCALAPPDATA}/CriptoGualet-Dev")
elseif(CMAKE_HOST_SYSTEM_NAME STREQUAL "Darwin")
  set(_db_dir "$ENV{HOME}/Library/Application Support/CriptoGualet-Dev")
else()
  set(_db_dir "$ENV{HOME}/.config/CriptoGualet-Dev")
endif()

if(NOT _db_dir OR NOT EXISTS "${_db_dir}")
  message(STATUS "reset-db: no developer database directory found at '${_db_dir}' - nothing to do")
  return()
endif()

set(_db_base "${_db_dir}/criptogualet-dev.db")

foreach(_suffix "" "-wal" "-shm")
  if(EXISTS "${_db_base}${_suffix}")
    file(REMOVE "${_db_base}${_suffix}")
    message(STATUS "reset-db: removed ${_db_base}${_suffix}")
  endif()
endforeach()
