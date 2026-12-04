cmake_minimum_required(VERSION 3.16)
if(NOT DEFINED CMAKE_TOOLCHAIN_FILE)
  set(CMAKE_TOOLCHAIN_FILE "$ENV{VITASDK}/share/vita.toolchain.cmake" CACHE PATH "toolchain")
endif()
project(PSVACommunityTLS LANGUAGES C CXX)
include("$ENV{VITASDK}/share/vita.cmake" REQUIRED)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CLIENT "${CMAKE_CURRENT_SOURCE_DIR}/..")
set(CA_BUNDLE "${CMAKE_CURRENT_SOURCE_DIR}/ca-bundle.pem" CACHE FILEPATH "Verified Mozilla CA bundle")
set(CA_NOTICE "${CMAKE_CURRENT_SOURCE_DIR}/CA-NOTICE.txt")
if(NOT EXISTS "${CA_BUNDLE}")
  message(FATAL_ERROR "Verified CA bundle required; use CI preparation")
endif()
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
vita_create_vpk(PSVACommunityTLS.vpk PSVACTLS1 eboot.bin VERSION "01.00" NAME "PSVitaAlive TLS Diagnostic"
  FILE "${CA_BUNDLE}" community/ca-bundle.pem
  FILE "${CA_NOTICE}" community/CA-NOTICE.txt)
