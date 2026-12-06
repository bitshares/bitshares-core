# ---------------------------------------------------------------------------
# Findoqs.cmake — find-module stub for liboqs (BTS-PQ-1 WP-C0, step 5)
#
# liboqs is the post-quantum crypto library used for agility and interop
# testing only (never shipped as a production validation claim). This stub
# locates a liboqs installation and sets:
#
#  oqs_FOUND        - true if liboqs was found
#  oqs_INCLUDE_DIRS - include directories
#  oqs_LIBRARIES    - libraries to link
#  oqs_VERSION      - version string (if discoverable)
#
# Search paths: /usr, /usr/local, /opt/liboqs, OQS_ROOT, OQS_DIR
# ---------------------------------------------------------------------------

include(FindPackageHandleStandardArgs)

find_path(oqs_INCLUDE_DIRS
  NAMES oqs/oqs.h
  HINTS ${OQS_ROOT} ${OQS_DIR}
  PATH_SUFFIXES include
  PATHS /usr /usr/local /opt/liboqs
)

find_library(oqs_LIBRARIES
  NAMES oqs
  HINTS ${OQS_ROOT} ${OQS_DIR}
  PATH_SUFFIXES lib lib64
  PATHS /usr /usr/local /opt/liboqs
)

# Version: attempt to read from oqs.h if present
set(oqs_VERSION "")
if(oqs_INCLUDE_DIRS)
  set(_v "${oqs_INCLUDE_DIRS}/oqs/oqs.h")
  if(EXISTS "${_v}")
    file(STRINGS "${_v}" _oqs_version_str
      REGEX "OQS_VERSION")
    if(_oqs_version_str)
      string(REGEX REPLACE ".*\"([0-9]+\\.[0-9]+\\.[0-9a-z]+).*\""
             "\\1" oqs_VERSION "${_oqs_version_str}")
    endif()
  endif()
endif()

find_package_handle_standard_args(oqs
  REQUIRED_VARS oqs_INCLUDE_DIRS oqs_LIBRARIES
  VERSION_VAR oqs_VERSION)

mark_as_advanced(oqs_INCLUDE_DIRS oqs_LIBRARIES oqs_VERSION)
