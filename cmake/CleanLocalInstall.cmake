file(REAL_PATH "${CMAKE_CURRENT_LIST_DIR}/.." workspace)
set(local_install "${workspace}/install")
cmake_path(ABSOLUTE_PATH CMAKE_INSTALL_PREFIX NORMALIZE OUTPUT_VARIABLE install_prefix)

# Clean only the repository's generated install directory.
if(NOT install_prefix STREQUAL local_install OR NOT "$ENV{DESTDIR}" STREQUAL "")
    return()
endif()

file(LOCK "${workspace}/.install.lock" GUARD PROCESS TIMEOUT 60)
file(REAL_PATH "${local_install}" resolved_install)
if(IS_SYMLINK "${local_install}" OR NOT resolved_install STREQUAL local_install)
    message(FATAL_ERROR "The local install folder must be a directory inside the repository: ${local_install}")
endif()

file(REMOVE_RECURSE "${local_install}")
if(EXISTS "${local_install}")
    message(FATAL_ERROR "Could not clean ${local_install}. Close any running copy from that folder and retry.")
endif()
