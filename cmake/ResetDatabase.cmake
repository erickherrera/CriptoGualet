# -----------------------------------------------------------------------------
# ResetDatabase.cmake
# -----------------------------------------------------------------------------
# Development helper - deletes the local CriptoGualet application database
# (main db plus -wal/-shm sidecar files) so the app starts from a clean slate.
#
# Intentionally run ONLY when explicitly requested:
#   cmake --build <build-dir> --target reset-db
#
# The build system must never delete user data as a side effect of configuring
# or building, which is why this is a script + custom target instead of a
# configure-time file(REMOVE).
# -----------------------------------------------------------------------------

if(CMAKE_SYSTEM_NAME STREQUAL "Windows")
  set(_db_dir "$ENV{LOCALAPPDATA}/CriptoGualet")
elseif(CMAKE_SYSTEM_NAME STREQUAL "Darwin")
  set(_db_dir "$ENV{HOME}/Library/Application Support/CriptoGualet")
else()
  set(_db_dir "$ENV{HOME}/.config/CriptoGualet")
endif()

if(NOT _db_dir OR NOT EXISTS "${_db_dir}")
  message(STATUS "reset-db: no database directory found at '${_db_dir}' - nothing to do")
  return()
endif()

set(_db_base "${_db_dir}/criptogualet.db")

foreach(_suffix "" "-wal" "-shm")
  if(EXISTS "${_db_base}${_suffix}")
    file(REMOVE "${_db_base}${_suffix}")
    message(STATUS "reset-db: removed ${_db_base}${_suffix}")
  endif()
endforeach()
