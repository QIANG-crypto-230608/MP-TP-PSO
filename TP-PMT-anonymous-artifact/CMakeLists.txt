cmake_minimum_required(VERSION 3.20)

project(tp_pmt_artifact LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

set(TP_PMT_DEPS_PREFIX "${CMAKE_SOURCE_DIR}/third_party/install" CACHE PATH
    "Prefix containing compatible volePSI, libOTe, cryptoTools, secureJoin, and fmt")
set(MPSU_ROOT "${CMAKE_SOURCE_DIR}/third_party/mpsu" CACHE PATH
    "Bundled minimal MPSU source tree")

if(NOT EXISTS "${MPSU_ROOT}/mpso/mqssPMT.cpp" OR
   NOT EXISTS "${MPSU_ROOT}/shuffle/MShuffle.cpp")
  message(FATAL_ERROR "The bundled MPSU mq-ssPMT/shuffle sources are incomplete")
endif()

list(PREPEND CMAKE_PREFIX_PATH "${TP_PMT_DEPS_PREFIX}")

find_package(volePSI REQUIRED CONFIG)
find_package(cryptoTools REQUIRED CONFIG)
find_package(libOTe REQUIRED CONFIG)
find_package(fmt REQUIRED CONFIG)
find_package(Threads REQUIRED)

find_path(SECUREJOIN_INCLUDE_DIR
  NAMES secure-join/Prf/AltModPrfProto.h
  HINTS "${TP_PMT_DEPS_PREFIX}"
  PATH_SUFFIXES include/secureJoin include
  REQUIRED
)
find_library(SECUREJOIN_LIBRARY
  NAMES secureJoin
  HINTS "${TP_PMT_DEPS_PREFIX}"
  PATH_SUFFIXES lib
  REQUIRED
)

find_package(PkgConfig QUIET)
if(PkgConfig_FOUND)
  pkg_check_modules(LIBSODIUM QUIET IMPORTED_TARGET libsodium)
endif()

if(TARGET PkgConfig::LIBSODIUM)
  set(TP_PMT_SODIUM_TARGET PkgConfig::LIBSODIUM)
else()
  find_path(LIBSODIUM_INCLUDE_DIR sodium.h REQUIRED)
  find_library(LIBSODIUM_LIBRARY sodium REQUIRED)
  add_library(tp_pmt_sodium UNKNOWN IMPORTED)
  set_target_properties(tp_pmt_sodium PROPERTIES
    IMPORTED_LOCATION "${LIBSODIUM_LIBRARY}"
    INTERFACE_INCLUDE_DIRECTORIES "${LIBSODIUM_INCLUDE_DIR}"
  )
  set(TP_PMT_SODIUM_TARGET tp_pmt_sodium)
endif()

add_executable(main
  src/main.cpp
  src/protocol_common.cpp
  src/mp_tp_psi_agg.cpp
  src/mp_tp_pmt.cpp
  src/mp_tp_pmt_2.cpp
  src/tp_pmt.cpp
  src/tp_psd.cpp
  src/tp_psymd.cpp
  test/test_mp_tp_psi_agg.cpp
  test/test_mp_tp_pmt.cpp
  test/test_mp_tp_pmt_2.cpp
  test/test_utils.cpp
  test/test_tp_pmt.cpp
  test/test_tp_psd.cpp
  test/test_tp_psymd.cpp
  "${MPSU_ROOT}/common/util.cpp"
  "${MPSU_ROOT}/lowMC/LowMC.cpp"
  "${MPSU_ROOT}/lowMC/lowmcDecGmw.cpp"
  "${MPSU_ROOT}/circuit/Circuit.cpp"
  "${MPSU_ROOT}/mpso/mqssPMT.cpp"
  "${MPSU_ROOT}/mpso/ssVODM.cpp"
  "${MPSU_ROOT}/shuffle/MShuffle.cpp"
  "${MPSU_ROOT}/shuffle/ShareCorrelationGen.cpp"
)

target_include_directories(main PRIVATE
  "${CMAKE_SOURCE_DIR}/src"
  "${CMAKE_SOURCE_DIR}/test"
  "${SECUREJOIN_INCLUDE_DIR}"
  "${MPSU_ROOT}/common"
  "${MPSU_ROOT}/lowMC"
  "${MPSU_ROOT}/circuit"
  "${MPSU_ROOT}/mpso"
  "${MPSU_ROOT}/shuffle"
)

target_link_libraries(main PRIVATE
  "${SECUREJOIN_LIBRARY}"
  oc::cryptoTools
  oc::libOTe
  visa::volePSI
  fmt::fmt
  Threads::Threads
  ${TP_PMT_SODIUM_TARGET}
)

target_compile_options(main PRIVATE -O3 -Wall -Wextra -Wpedantic)
if(CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64|i.86")
  target_compile_options(main PRIVATE -mpclmul -maes -msse2 -msse4.1)
endif()

set_target_properties(main PROPERTIES
  RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}"
)
