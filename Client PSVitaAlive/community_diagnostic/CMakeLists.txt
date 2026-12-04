cmake_minimum_required(VERSION 3.16)
if(NOT DEFINED CMAKE_TOOLCHAIN_FILE)
  set(CMAKE_TOOLCHAIN_FILE "$ENV{VITASDK}/share/vita.toolchain.cmake" CACHE PATH "toolchain")
endif()
project(PSVACommunityTLS LANGUAGES C CXX)
include("$ENV{VITASDK}/share/vita.cmake" REQUIRED)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CLIENT "${CMAKE_CURRENT_SOURCE_DIR}/..")
add_executable(PSVACommunityTLS main.cpp "${CLIENT}/source/network/community_http_client.cpp" "${CLIENT}/source/network/community_health_parser.cpp" "${CLIENT}/source/network/curl_lifecycle.cpp")
target_include_directories(PSVACommunityTLS PRIVATE "${CLIENT}/include")
set_source_files_properties("${CLIENT}/source/network/community_http_client.cpp" PROPERTIES COMPILE_DEFINITIONS "PSVITAALIVE_CURL_LIFECYCLE_PROXY")
target_compile_options(PSVACommunityTLS PRIVATE -Os)
# Static dependencies must follow their consumers (vita2d and curl).
target_link_libraries(PSVACommunityTLS
  vita2d png jpeg
  SceDisplay_stub SceGxm_stub ScePgf_stub SceCommonDialog_stub
  SceAppMgr_stub SceCtrl_stub SceSysmodule_stub SceNet_stub SceNetCtl_stub
  SceIofilemgr_stub SceLibKernel_stub SceSysmem_stub
  curl ssl crypto zstd z m
  "-Wl,--start-group" stdc++ pthread "-Wl,--end-group")
vita_create_self(eboot.bin PSVACommunityTLS UNSAFE)
# Explicit packing, preserving paths with spaces.
add_custom_command(OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/PSVACommunityTLS.vpk"
  COMMAND ${VITA_MKSFOEX} -d PARENTAL_LEVEL=1 -s APP_VER=01.03 -s TITLE_ID=PSVACTLS1 "PSVitaAlive TLS Diagnostic" diagnostic-param.sfo
  COMMAND ${VITA_PACK_VPK} -s diagnostic-param.sfo -b eboot.bin PSVACommunityTLS.vpk
  WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
  DEPENDS eboot.bin-self
  VERBATIM)
add_custom_target(PSVACommunityTLS-package ALL DEPENDS "${CMAKE_CURRENT_BINARY_DIR}/PSVACommunityTLS.vpk")
