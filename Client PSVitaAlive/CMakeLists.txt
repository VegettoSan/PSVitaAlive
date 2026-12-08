cmake_minimum_required(VERSION 3.16)

if(NOT DEFINED CMAKE_TOOLCHAIN_FILE)
  if(DEFINED ENV{VITASDK})
    set(CMAKE_TOOLCHAIN_FILE "$ENV{VITASDK}/share/vita.toolchain.cmake" CACHE PATH "toolchain")
  else()
    message(FATAL_ERROR "Please define VITASDK to point to your SDK path!")
  endif()
endif()

project(PSVitaAlive)
include("$ENV{VITASDK}/share/vita.cmake" REQUIRED)

set(VITA_APP_NAME "PSVitaAlive")
set(VITA_TITLEID  "PSVAS1178")
set(VITA_VERSION "02.25")
set(VITA_MKSFOEX_FLAGS "${VITA_MKSFOEX_FLAGS} -d PARENTAL_LEVEL=1")

# PSM Runtime helper: separate kernel target, loaded only on demand.
add_subdirectory(psm_runtime_driver)

set(SOURCES
  source/main.cpp
  source/ui/search_keyboard.cpp
  source/diagnostic_logger.cpp
  source/storage/storage_manager.cpp
  source/storage/storage_maintenance.cpp
  source/storage/installed_data_manager.cpp
  source/storage/installed_directory_cache.cpp
  source/storage/installed_directory_codec.cpp
  source/network/http_client.cpp
  source/network/community_preview.cpp
  source/network/community_sticker_cache.cpp
  source/network/community_stats_parser.cpp
  source/network/archive_service_probe.cpp
  source/network/parallel_archive_download.cpp
  source/network/curl_lifecycle.cpp
  third_party/pkg2zip/pkg2zip_aes.c
  third_party/pkg2zip/pkg2zip_crc32.c
  third_party/pkg2zip/pkg2zip_out.c
  third_party/pkg2zip/pkg2zip_psp.c
  third_party/pkg2zip/pkg2zip_sys_vita.c
  third_party/pkg2zip/miniz_tdef.c
  third_party/pkg2zip/psp_pkg_unpack.c
  source/network/download_manager.cpp
  source/network/mediafire_resolver.cpp
  source/network/error_reporter.cpp
  source/network/news_manager.cpp
  source/archive/zip_extractor.cpp
  source/archive/format_detector.cpp
  source/installer/homebrew_installer.cpp
  source/installer/fake_package_builder.cpp
  source/installer/vita_installer.cpp
  source/installer/psp_installer.cpp
  source/installer/license_helper.cpp
  source/installer/plugin_detector.cpp
  source/installer/tai_config_editor.cpp
  source/installer/refresh_manager.cpp
  source/installer/bgdl_client.cpp
  source/installer/pkg_bgdl_installer.cpp
  source/installer/app_settings.cpp
  source/installer/install_dispatcher.cpp
  source/installer/install_controller.cpp
  source/installer/queue_coordinator.cpp
  source/installer/psm_runtime_installer.cpp
  source/catalog/catalog_parser.cpp
  third_party/yyjson/yyjson.c
  source/catalog/catalog_manager.cpp
  source/update/update_checker.cpp
  source/update/startup_update_manager.cpp
  source/update/update_decision.cpp
  source/update/installed_release_tracker.cpp
  source/ui/ui_types.cpp
  source/ui/image_cache.cpp
  source/ui/ui_font.cpp
  source/ui/mascot_manager.cpp
  source/ui/full_catalog_screen.cpp
  source/ui/web_page_link.cpp
  source/ui/web_qr_guide.cpp
  source/ui/qr_code.cpp
  third_party/qrcodegen/qrcodegen.c
  source/localization/language.cpp
  source/localization/localization.cpp
)

add_executable(${PROJECT_NAME} ${SOURCES})
set_source_files_properties(third_party/yyjson/yyjson.c PROPERTIES
  COMPILE_OPTIONS "-O2"
  COMPILE_DEFINITIONS "YYJSON_DISABLE_WRITER=1;YYJSON_DISABLE_UTILS=1;YYJSON_DISABLE_INCR_READER=1;YYJSON_DISABLE_UNALIGNED_MEMORY_ACCESS=1"
)

# A staging build is opt-in. It never accepts a server URL or CA from the user
# settings, catalog, network, or memory-card files. Nothing below is a secret.
target_include_directories(${PROJECT_NAME} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../community/beta")
set(PSVA_ACCOUNT_BETA_ORIGIN "")
set(_psva_rc_default OFF)
if("$ENV{GITHUB_REF}" STREQUAL "refs/heads/main"
   OR "$ENV{GITHUB_REF}" STREQUAL "refs/heads/feature/community-client-preview"
   OR "$ENV{GITHUB_REF}" STREQUAL "refs/heads/feature/vita-account-icon-polish")
  set(_psva_rc_default ON)
endif()
option(PSVA_COMMUNITY_RELEASE_CANDIDATE "Use the stable Accounts contract" ${_psva_rc_default})
if(PSVA_COMMUNITY_RELEASE_CANDIDATE)
  set(PSVA_ACCOUNT_BETA_ORIGIN "https://accounts.vegettosandev.com")
  target_compile_definitions(${PROJECT_NAME} PRIVATE PSVA_COMMUNITY_RELEASE_CANDIDATE=1)
elseif("$ENV{GITHUB_REF}" STREQUAL "refs/heads/feature/community-client-preview")
  set(PSVA_ACCOUNT_BETA_ORIGIN "https://psvitaalive-accounts-beta.juanpinzon500.workers.dev")
  target_compile_definitions(${PROJECT_NAME} PRIVATE PSVA_ACCOUNT_BETA_ENABLED=1)
endif()
set(PSVA_COMMENT_STAGE_ORIGIN "" CACHE STRING "Dedicated HTTPS comment staging origin")
set(PSVA_COMMENT_STAGE_CA_FILE "" CACHE FILEPATH "Public CA PEM for comment staging")
set(PSVA_COMMENT_STAGE_CA_SHA256 "" CACHE STRING "Expected SHA256 of the public CA PEM")
# Only the development branch artifact enables the temporary write pilot.
if(PSVA_COMMUNITY_RELEASE_CANDIDATE OR ("$ENV{GITHUB_REF}" STREQUAL "refs/heads/feature/community-client-preview"
    AND NOT (PSVA_COMMENT_STAGE_ORIGIN OR PSVA_COMMENT_STAGE_CA_FILE OR PSVA_COMMENT_STAGE_CA_SHA256)))
  if(PSVA_COMMUNITY_RELEASE_CANDIDATE)
    set(PSVA_COMMENT_STAGE_ORIGIN "")
  else()
    set(PSVA_COMMENT_STAGE_ORIGIN "https://psvitaalive-dbtb-preview.juanpinzon500.workers.dev")
  endif()
  set(PSVA_COMMENT_STAGE_CA_FILE "${CMAKE_CURRENT_SOURCE_DIR}/../community/preview/stage-ca.pem")
  set(PSVA_COMMENT_STAGE_CA_SHA256 "ed5a438c6692c788d4c7ad6aeab55d98caba4ef27eca50354e66c692fc858543")
endif()
if(PSVA_COMMENT_STAGE_ORIGIN OR PSVA_COMMENT_STAGE_CA_FILE OR PSVA_COMMENT_STAGE_CA_SHA256)
  if((NOT PSVA_COMMUNITY_RELEASE_CANDIDATE AND NOT PSVA_COMMENT_STAGE_ORIGIN MATCHES "^https://[a-z0-9-]+([.][a-z0-9-]+)+$")
      OR PSVA_COMMENT_STAGE_ORIGIN STREQUAL "https://api-psvitaalive.vegettosandev.com"
      OR NOT EXISTS "${PSVA_COMMENT_STAGE_CA_FILE}")
    message(FATAL_ERROR "Comment test requires an isolated HTTPS origin and a public CA PEM")
  endif()
  file(SHA256 "${PSVA_COMMENT_STAGE_CA_FILE}" PSVA_STAGE_ACTUAL_SHA)
  string(TOLOWER "${PSVA_COMMENT_STAGE_CA_SHA256}" PSVA_STAGE_EXPECTED_SHA)
  file(SIZE "${PSVA_COMMENT_STAGE_CA_FILE}" PSVA_STAGE_CA_BYTES)
  if(NOT PSVA_STAGE_ACTUAL_SHA STREQUAL PSVA_STAGE_EXPECTED_SHA OR PSVA_STAGE_CA_BYTES GREATER 524288)
    message(FATAL_ERROR "Comment test CA digest/size mismatch")
  endif()
  file(READ "${PSVA_COMMENT_STAGE_CA_FILE}" PSVA_COMMENT_STAGE_CA_PEM)
  if(NOT PSVA_COMMENT_STAGE_CA_PEM MATCHES "-----BEGIN CERTIFICATE-----"
      OR PSVA_COMMENT_STAGE_CA_PEM MATCHES "PRIVATE KEY|PSVA_CERT")
    message(FATAL_ERROR "Comment test needs public certificates only")
  endif()
  configure_file(cmake/community_stage_config.hpp.in "${CMAKE_CURRENT_BINARY_DIR}/community_stage_config.hpp" @ONLY)
  target_include_directories(${PROJECT_NAME} PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
  target_compile_definitions(${PROJECT_NAME} PRIVATE PSVA_COMMUNITY_TRANSPORT_CONFIG=1)
  if(NOT PSVA_COMMUNITY_RELEASE_CANDIDATE)
    target_compile_definitions(${PROJECT_NAME} PRIVATE PSVA_COMMENT_STAGE_ENABLED=1)
  endif()
endif()


set_source_files_properties(source/network/http_client.cpp source/network/community_preview.cpp source/network/community_sticker_cache.cpp PROPERTIES
  COMPILE_DEFINITIONS "PSVITAALIVE_CURL_LIFECYCLE_PROXY"
)

# Vita ELF text segment has limited room for SCE metadata at conversion time.
# Keep the network transport code compact without reducing optimization of
# zlib/libzip, rendering, or the rest of the client.
set_source_files_properties(
  source/network/http_client.cpp
  source/network/parallel_archive_download.cpp
  source/network/download_manager.cpp
  source/archive/zip_extractor.cpp
  source/installer/install_controller.cpp
  source/installer/queue_coordinator.cpp
  source/diagnostic_logger.cpp
  PROPERTIES COMPILE_OPTIONS "-Os"
)
# PS Vita SCE ELF segments need spare space for vita-elf-create metadata.
# The UI dispatcher is the largest translation unit. Optimize for footprint,
# without affecting zlib/libzip or the independent extraction workers.
set_source_files_properties(
  source/ui/full_catalog_screen.cpp
  source/storage/installed_data_manager.cpp
  source/storage/installed_directory_cache.cpp
  source/storage/installed_directory_codec.cpp
  PROPERTIES COMPILE_OPTIONS "-Os"
)

set_source_files_properties(source/network/curl_lifecycle.cpp PROPERTIES
  COMPILE_DEFINITIONS "PSVITAALIVE_CURL_LIFECYCLE_IMPL"
)

set_source_files_properties(
  third_party/pkg2zip/pkg2zip_aes.c
  third_party/pkg2zip/pkg2zip_crc32.c
  third_party/pkg2zip/pkg2zip_out.c
  third_party/pkg2zip/pkg2zip_psp.c
  third_party/pkg2zip/pkg2zip_sys_vita.c
  third_party/pkg2zip/miniz_tdef.c
  third_party/pkg2zip/psp_pkg_unpack.c
  PROPERTIES LANGUAGE C
)

target_include_directories(${PROJECT_NAME} PRIVATE
  ${CMAKE_SOURCE_DIR}/include
  ${CMAKE_SOURCE_DIR}/source
  ${CMAKE_CURRENT_SOURCE_DIR}/third_party/pkg2zip
  ${CMAKE_CURRENT_SOURCE_DIR}/third_party/qrcodegen
  ${CMAKE_CURRENT_SOURCE_DIR}/third_party/yyjson
)

target_compile_options(${PROJECT_NAME} PRIVATE
  $<$<COMPILE_LANGUAGE:CXX>:-fno-rtti>
)

target_compile_definitions(${PROJECT_NAME} PRIVATE
  PSVITAALIVE_VERSION="${VITA_VERSION}"
)

option(PSVITAALIVE_ENABLE_PERFORMANCE_DIAGNOSTICS
  "Enable temporary client profiling traces (not needed for support reports)" OFF)
if(PSVITAALIVE_ENABLE_PERFORMANCE_DIAGNOSTICS)
  target_compile_definitions(${PROJECT_NAME} PRIVATE
    PSVITAALIVE_ENABLE_PERFORMANCE_DIAGNOSTICS=1
    PSVITAALIVE_ENABLE_CATALOG_TRACE=1)
endif()

# One-shot catalog timings for on-device measurements. Normal releases keep
# these off independently of the general performance diagnostics setting.
option(PSVITAALIVE_ENABLE_CATALOG_LOAD_METRICS "Measure local catalog opens on Vita" OFF)
if(PSVITAALIVE_ENABLE_CATALOG_LOAD_METRICS)
  set_property(SOURCE
    source/main.cpp
    source/catalog/catalog_manager.cpp
    source/catalog/catalog_parser.cpp
    source/ui/full_catalog_screen.cpp
    APPEND PROPERTY COMPILE_DEFINITIONS PSVITAALIVE_ENABLE_CATALOG_LOAD_METRICS=1)
endif()

option(PSVITAALIVE_USE_MBEDTLS_CURL
  "Link curl against mbedTLS instead of the VitaSDK-bundled OpenSSL (requires curl-mbedtls package)"
  OFF)

target_link_libraries(${PROJECT_NAME}
  vita2d
  vita2d
  png
  jpeg
  zip
  SceDisplay_stub
  SceCtrl_stub
  SceTouch_stub
  SceSysmodule_stub
  SceLibJson_stub
  SceAppMgr_stub
  SceAppUtil_stub
  # vita2d's static object needs this symbol even though the embedded
  # QWERTY does not initialize or update Sony CommonDialog.
  SceCommonDialog_stub
  SceIofilemgr_stub
  SceLibKernel_stub
  SceSysmem_stub
  ScePower_stub
  SceNet_stub
  SceNetCtl_stub
  ScePromoterUtil_stub
  SceShellSvc_stub
  SceVshBridge_stub
  taihen_stub
  SceGxm_stub
  ScePgf_stub
  freetype
  zstd
  lzma
  bz2
  z
  curl
  m
)

if(PSVITAALIVE_USE_MBEDTLS_CURL)
  message(STATUS "PSVitaAlive TLS: mbedTLS-backed curl (PSVITAALIVE_USE_MBEDTLS_CURL=ON)")
  target_link_libraries(${PROJECT_NAME} mbedtls mbedx509 mbedcrypto)
  target_compile_definitions(${PROJECT_NAME} PRIVATE PSVITAALIVE_CURL_MBEDTLS=1)
else()
  message(STATUS "PSVitaAlive TLS: OpenSSL (stock VitaSDK)")
  target_link_libraries(${PROJECT_NAME} ssl crypto)
endif()

# VitaSDK uses static archives. In the 2026.08 image, both OpenSSL 1.1.1 and
# GCC libstdc++ (C++ static-local guards) reference pthread_once/rwlock APIs.
# Scan stdc++ and pthread as a small linker group AFTER the TLS archives.
# Do not add -pthread globally: that caused duplicate pthread definitions
# with this GCC/VitaSDK toolchain. This changes link resolution only.
target_link_libraries(${PROJECT_NAME}
  "-Wl,--start-group"
  stdc++
  pthread
  "-Wl,--end-group"
)

# ---------------------------------------------------------------------------
# PSVitaAlive Updater (TITLE_ID PSVAUPDT1)
# ---------------------------------------------------------------------------
set(UPDATER_TITLEID "PSVAUPDT1")
set(UPDATER_APP_NAME "PSVitaAlive Updater")
set(UPDATER_SOURCES updater/main.c)

add_executable(PSVitaAliveUpdater ${UPDATER_SOURCES})
target_link_libraries(PSVitaAliveUpdater
  vita2d
  png
  jpeg
  z
  SceDisplay_stub
  SceGxm_stub
  ScePgf_stub
  SceCommonDialog_stub
  SceSysmodule_stub
  SceAppMgr_stub
  ScePromoterUtil_stub
  SceIofilemgr_stub
  SceLibKernel_stub
  m
)

vita_create_self(updater_eboot.bin PSVitaAliveUpdater UNSAFE)

set(UPDATER_PARAM_SFO "${CMAKE_CURRENT_BINARY_DIR}/updater_param.sfo")
add_custom_command(
  OUTPUT "${UPDATER_PARAM_SFO}"
  COMMAND ${VITA_MKSFOEX}
    -d PARENTAL_LEVEL=1
    -s APP_VER=01.00
    -s TITLE_ID=${UPDATER_TITLEID}
    "${UPDATER_APP_NAME}"
    "${UPDATER_PARAM_SFO}"
  COMMENT "Building updater param.sfo"
  VERBATIM
)
add_custom_target(PSVitaAliveUpdaterSfo ALL DEPENDS "${UPDATER_PARAM_SFO}")

vita_create_self(eboot.bin ${PROJECT_NAME} UNSAFE)

set(VPK_PARAM_SFO "${CMAKE_CURRENT_BINARY_DIR}/${PROJECT_NAME}.vpk_param.sfo")
set(VPK_OUT "${CMAKE_CURRENT_BINARY_DIR}/${PROJECT_NAME}.vpk.out")
set(VPK_FILE "${CMAKE_CURRENT_BINARY_DIR}/${PROJECT_NAME}.vpk")

# Bundle the same fallback used by the website, with no runtime download.
set(ACCOUNTS_VPK_IMAGE_ARGS)
set(ACCOUNTS_VPK_IMAGE_DEPENDS)
if(PSVA_ACCOUNT_BETA_ORIGIN)
  set(ACCOUNTS_VPK_IMAGE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/../authors/icon/autoricon.png")
  set(ACCOUNTS_VPK_IMAGE_ARGS -a "${ACCOUNTS_VPK_IMAGE_DEPENDS}=ui/account-avatar.png")
endif()

add_custom_command(
  OUTPUT "${VPK_OUT}"
  COMMAND ${VITA_MKSFOEX}
    -d PARENTAL_LEVEL=1
    -s APP_VER=${VITA_VERSION}
    -s TITLE_ID=${VITA_TITLEID}
    "${VITA_APP_NAME}"
    "${VPK_PARAM_SFO}"
  COMMAND ${VITA_PACK_VPK}
    -a "../assets/sce_sys=sce_sys"
    -a "../assets/ui=ui"
    ${ACCOUNTS_VPK_IMAGE_ARGS}
    -a "../assets/lang=lang"
    -a "../assets/network/sticker-ca.pem=network/sticker-ca.pem"
    -a "../assets/font=font"
    -a "../assets/mascots=mascots"
    -a "../third_party/yyjson/LICENSE=licenses/yyjson.txt"
    -a "updater_eboot.bin=updater/eboot.bin"
    -a "updater_param.sfo=updater/param.sfo"
    -a "psm_runtime_driver.skprx=psm_runtime_driver.skprx"
    -s "${PROJECT_NAME}.vpk_param.sfo"
    -b "eboot.bin"
    "${PROJECT_NAME}.vpk.out"
  WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
  DEPENDS
    eboot.bin-self
    updater_eboot.bin-self
    psm_runtime_driver.skprx-self
    PSVitaAliveUpdaterSfo
    "${CMAKE_SOURCE_DIR}/assets/sce_sys"
    "${CMAKE_SOURCE_DIR}/assets/ui"
    ${ACCOUNTS_VPK_IMAGE_DEPENDS}
    "${CMAKE_SOURCE_DIR}/assets/lang"
    "${CMAKE_SOURCE_DIR}/assets/network/sticker-ca.pem"
    "${CMAKE_SOURCE_DIR}/assets/font"
    "${CMAKE_SOURCE_DIR}/assets/mascots"
    "${CMAKE_CURRENT_SOURCE_DIR}/third_party/yyjson/LICENSE"
  COMMENT "Building vpk ${PROJECT_NAME}"
  VERBATIM
)

add_custom_target(${PROJECT_NAME}-vpk
  ALL
  DEPENDS "${VPK_OUT}"
  COMMAND ${CMAKE_COMMAND} -E copy "${VPK_OUT}" "${VPK_FILE}"
  BYPRODUCTS "${VPK_FILE}"
)

if(TARGET eboot.bin-self)
  add_dependencies(${PROJECT_NAME}-vpk eboot.bin-self)
endif()
if(TARGET psm_runtime_driver.skprx-self)
  add_dependencies(${PROJECT_NAME}-vpk psm_runtime_driver.skprx-self)
endif()

message(STATUS "PSVitaAlive configured. TitleID=${VITA_TITLEID}")
