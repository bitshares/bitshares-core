# ---------------------------------------------------------------------------
# FindAWSLC.cmake — find-module stub for AWS-LC (BTS-PQ-1 WP-C0, step 5)
#
# AWS-LC is the FIPS-aligned crypto backend (FIPS 3.1 CMVP-validated ML-KEM;
# FIPS 4.x adds ML-DSA). This stub locates an AWS-LC installation and sets:
#
#  AWSLC_FOUND        - true if AWS-LC was found
#  AWSLC_INCLUDE_DIRS - include directories
#  AWSLC_LIBRARIES    - libraries to link
#  AWSLC_VERSION      - version string (if discoverable)
#
# Search paths: /usr, /usr/local, /opt/aws-lc, AWSLC_ROOT, AWSLC_DIR
# ---------------------------------------------------------------------------

include(FindPackageHandleStandardArgs)

find_path(AWSLC_INCLUDE_DIRS
  NAMES aws-lc/ssl.h openssl/ssl.h
  HINTS ${AWSLC_ROOT} ${AWSLC_DIR}
  PATH_SUFFIXES include
  PATHS /usr /usr/local /opt/aws-lc
)

find_library(AWSLC_LIBRARIES
  NAMES aws-lc libcrypto
  HINTS ${AWSLC_ROOT} ${AWSLC_DIR}
  PATH_SUFFIXES lib lib64
  PATHS /usr /usr/local /opt/aws-lc
)

# Version: attempt to read from a version header if present
set(AWSLC_VERSION "")
if(AWSLC_INCLUDE_DIRS)
  foreach(h aws-lc/opensslv.h openssl/opensslv.h)
    set(_v "${AWSLC_INCLUDE_DIRS}/${h}")
    if(EXISTS "${_v}")
      file(STRINGS "${_v}" _aws_lc_version_str
        REGEX "OPENSSL_VERSION_TEXT")
      if(_aws_lc_version_str)
        string(REGEX REPLACE ".*\"([0-9]+\\.[0-9]+\\.[0-9a-z]+).*\""
               "\\1" AWSLC_VERSION "${_aws_lc_version_str}")
      endif()
      break()
    endif()
  endforeach()
endif()

find_package_handle_standard_args(AWSLC
  REQUIRED_VARS AWSLC_INCLUDE_DIRS AWSLC_LIBRARIES
  VERSION_VAR AWSLC_VERSION)

mark_as_advanced(AWSLC_INCLUDE_DIRS AWSLC_LIBRARIES AWSLC_VERSION)
