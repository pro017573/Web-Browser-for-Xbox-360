# Install script for directory: /home/user/mbedtls-xenon/include

# Set the install prefix
if(NOT DEFINED CMAKE_INSTALL_PREFIX)
  set(CMAKE_INSTALL_PREFIX "/usr/local")
endif()
string(REGEX REPLACE "/$" "" CMAKE_INSTALL_PREFIX "${CMAKE_INSTALL_PREFIX}")

# Set the install configuration name.
if(NOT DEFINED CMAKE_INSTALL_CONFIG_NAME)
  if(BUILD_TYPE)
    string(REGEX REPLACE "^[^A-Za-z0-9_]+" ""
           CMAKE_INSTALL_CONFIG_NAME "${BUILD_TYPE}")
  else()
    set(CMAKE_INSTALL_CONFIG_NAME "Release")
  endif()
  message(STATUS "Install configuration: \"${CMAKE_INSTALL_CONFIG_NAME}\"")
endif()

# Set the component getting installed.
if(NOT CMAKE_INSTALL_COMPONENT)
  if(COMPONENT)
    message(STATUS "Install component: \"${COMPONENT}\"")
    set(CMAKE_INSTALL_COMPONENT "${COMPONENT}")
  else()
    set(CMAKE_INSTALL_COMPONENT)
  endif()
endif()

# Is this installation the result of a crosscompile?
if(NOT DEFINED CMAKE_CROSSCOMPILING)
  set(CMAKE_CROSSCOMPILING "TRUE")
endif()

# Set path to fallback-tool for dependency-resolution.
if(NOT DEFINED CMAKE_OBJDUMP)
  set(CMAKE_OBJDUMP "/home/user/xsdk-gcc/bin/powerpc-xsdk-elf-objdump")
endif()

if(CMAKE_INSTALL_COMPONENT STREQUAL "Unspecified" OR NOT CMAKE_INSTALL_COMPONENT)
  file(INSTALL DESTINATION "${CMAKE_INSTALL_PREFIX}/include/mbedtls" TYPE FILE PERMISSIONS OWNER_READ OWNER_WRITE GROUP_READ WORLD_READ FILES
    "/home/user/mbedtls-xenon/include/mbedtls/aes.h"
    "/home/user/mbedtls-xenon/include/mbedtls/aria.h"
    "/home/user/mbedtls-xenon/include/mbedtls/asn1.h"
    "/home/user/mbedtls-xenon/include/mbedtls/asn1write.h"
    "/home/user/mbedtls-xenon/include/mbedtls/base64.h"
    "/home/user/mbedtls-xenon/include/mbedtls/bignum.h"
    "/home/user/mbedtls-xenon/include/mbedtls/block_cipher.h"
    "/home/user/mbedtls-xenon/include/mbedtls/build_info.h"
    "/home/user/mbedtls-xenon/include/mbedtls/camellia.h"
    "/home/user/mbedtls-xenon/include/mbedtls/ccm.h"
    "/home/user/mbedtls-xenon/include/mbedtls/chacha20.h"
    "/home/user/mbedtls-xenon/include/mbedtls/chachapoly.h"
    "/home/user/mbedtls-xenon/include/mbedtls/check_config.h"
    "/home/user/mbedtls-xenon/include/mbedtls/cipher.h"
    "/home/user/mbedtls-xenon/include/mbedtls/cmac.h"
    "/home/user/mbedtls-xenon/include/mbedtls/compat-2.x.h"
    "/home/user/mbedtls-xenon/include/mbedtls/config_adjust_legacy_crypto.h"
    "/home/user/mbedtls-xenon/include/mbedtls/config_adjust_legacy_from_psa.h"
    "/home/user/mbedtls-xenon/include/mbedtls/config_adjust_psa_from_legacy.h"
    "/home/user/mbedtls-xenon/include/mbedtls/config_adjust_psa_superset_legacy.h"
    "/home/user/mbedtls-xenon/include/mbedtls/config_adjust_ssl.h"
    "/home/user/mbedtls-xenon/include/mbedtls/config_adjust_x509.h"
    "/home/user/mbedtls-xenon/include/mbedtls/config_psa.h"
    "/home/user/mbedtls-xenon/include/mbedtls/constant_time.h"
    "/home/user/mbedtls-xenon/include/mbedtls/ctr_drbg.h"
    "/home/user/mbedtls-xenon/include/mbedtls/debug.h"
    "/home/user/mbedtls-xenon/include/mbedtls/des.h"
    "/home/user/mbedtls-xenon/include/mbedtls/dhm.h"
    "/home/user/mbedtls-xenon/include/mbedtls/ecdh.h"
    "/home/user/mbedtls-xenon/include/mbedtls/ecdsa.h"
    "/home/user/mbedtls-xenon/include/mbedtls/ecjpake.h"
    "/home/user/mbedtls-xenon/include/mbedtls/ecp.h"
    "/home/user/mbedtls-xenon/include/mbedtls/entropy.h"
    "/home/user/mbedtls-xenon/include/mbedtls/error.h"
    "/home/user/mbedtls-xenon/include/mbedtls/gcm.h"
    "/home/user/mbedtls-xenon/include/mbedtls/hkdf.h"
    "/home/user/mbedtls-xenon/include/mbedtls/hmac_drbg.h"
    "/home/user/mbedtls-xenon/include/mbedtls/lms.h"
    "/home/user/mbedtls-xenon/include/mbedtls/mbedtls_config.h"
    "/home/user/mbedtls-xenon/include/mbedtls/md.h"
    "/home/user/mbedtls-xenon/include/mbedtls/md5.h"
    "/home/user/mbedtls-xenon/include/mbedtls/memory_buffer_alloc.h"
    "/home/user/mbedtls-xenon/include/mbedtls/net_sockets.h"
    "/home/user/mbedtls-xenon/include/mbedtls/nist_kw.h"
    "/home/user/mbedtls-xenon/include/mbedtls/oid.h"
    "/home/user/mbedtls-xenon/include/mbedtls/pem.h"
    "/home/user/mbedtls-xenon/include/mbedtls/pk.h"
    "/home/user/mbedtls-xenon/include/mbedtls/pkcs12.h"
    "/home/user/mbedtls-xenon/include/mbedtls/pkcs5.h"
    "/home/user/mbedtls-xenon/include/mbedtls/pkcs7.h"
    "/home/user/mbedtls-xenon/include/mbedtls/platform.h"
    "/home/user/mbedtls-xenon/include/mbedtls/platform_time.h"
    "/home/user/mbedtls-xenon/include/mbedtls/platform_util.h"
    "/home/user/mbedtls-xenon/include/mbedtls/poly1305.h"
    "/home/user/mbedtls-xenon/include/mbedtls/private_access.h"
    "/home/user/mbedtls-xenon/include/mbedtls/psa_util.h"
    "/home/user/mbedtls-xenon/include/mbedtls/ripemd160.h"
    "/home/user/mbedtls-xenon/include/mbedtls/rsa.h"
    "/home/user/mbedtls-xenon/include/mbedtls/sha1.h"
    "/home/user/mbedtls-xenon/include/mbedtls/sha256.h"
    "/home/user/mbedtls-xenon/include/mbedtls/sha3.h"
    "/home/user/mbedtls-xenon/include/mbedtls/sha512.h"
    "/home/user/mbedtls-xenon/include/mbedtls/ssl.h"
    "/home/user/mbedtls-xenon/include/mbedtls/ssl_cache.h"
    "/home/user/mbedtls-xenon/include/mbedtls/ssl_ciphersuites.h"
    "/home/user/mbedtls-xenon/include/mbedtls/ssl_cookie.h"
    "/home/user/mbedtls-xenon/include/mbedtls/ssl_ticket.h"
    "/home/user/mbedtls-xenon/include/mbedtls/threading.h"
    "/home/user/mbedtls-xenon/include/mbedtls/timing.h"
    "/home/user/mbedtls-xenon/include/mbedtls/version.h"
    "/home/user/mbedtls-xenon/include/mbedtls/x509.h"
    "/home/user/mbedtls-xenon/include/mbedtls/x509_crl.h"
    "/home/user/mbedtls-xenon/include/mbedtls/x509_crt.h"
    "/home/user/mbedtls-xenon/include/mbedtls/x509_csr.h"
    )
endif()

if(CMAKE_INSTALL_COMPONENT STREQUAL "Unspecified" OR NOT CMAKE_INSTALL_COMPONENT)
  file(INSTALL DESTINATION "${CMAKE_INSTALL_PREFIX}/include/psa" TYPE FILE PERMISSIONS OWNER_READ OWNER_WRITE GROUP_READ WORLD_READ FILES
    "/home/user/mbedtls-xenon/include/psa/build_info.h"
    "/home/user/mbedtls-xenon/include/psa/crypto.h"
    "/home/user/mbedtls-xenon/include/psa/crypto_adjust_auto_enabled.h"
    "/home/user/mbedtls-xenon/include/psa/crypto_adjust_config_dependencies.h"
    "/home/user/mbedtls-xenon/include/psa/crypto_adjust_config_key_pair_types.h"
    "/home/user/mbedtls-xenon/include/psa/crypto_adjust_config_synonyms.h"
    "/home/user/mbedtls-xenon/include/psa/crypto_builtin_composites.h"
    "/home/user/mbedtls-xenon/include/psa/crypto_builtin_key_derivation.h"
    "/home/user/mbedtls-xenon/include/psa/crypto_builtin_primitives.h"
    "/home/user/mbedtls-xenon/include/psa/crypto_compat.h"
    "/home/user/mbedtls-xenon/include/psa/crypto_config.h"
    "/home/user/mbedtls-xenon/include/psa/crypto_driver_common.h"
    "/home/user/mbedtls-xenon/include/psa/crypto_driver_contexts_composites.h"
    "/home/user/mbedtls-xenon/include/psa/crypto_driver_contexts_key_derivation.h"
    "/home/user/mbedtls-xenon/include/psa/crypto_driver_contexts_primitives.h"
    "/home/user/mbedtls-xenon/include/psa/crypto_extra.h"
    "/home/user/mbedtls-xenon/include/psa/crypto_legacy.h"
    "/home/user/mbedtls-xenon/include/psa/crypto_platform.h"
    "/home/user/mbedtls-xenon/include/psa/crypto_se_driver.h"
    "/home/user/mbedtls-xenon/include/psa/crypto_sizes.h"
    "/home/user/mbedtls-xenon/include/psa/crypto_struct.h"
    "/home/user/mbedtls-xenon/include/psa/crypto_types.h"
    "/home/user/mbedtls-xenon/include/psa/crypto_values.h"
    )
endif()

string(REPLACE ";" "\n" CMAKE_INSTALL_MANIFEST_CONTENT
       "${CMAKE_INSTALL_MANIFEST_FILES}")
if(CMAKE_INSTALL_LOCAL_ONLY)
  file(WRITE "/home/user/xbox-browser/phase3_browser/build/mbedtls/include/install_local_manifest.txt"
     "${CMAKE_INSTALL_MANIFEST_CONTENT}")
endif()
