# CPU entropy, prediction and recipe replay have no device dependencies.
# The frame and archive frontends are compiled once for all enabled backends.
set(spd2 "${CMAKE_SOURCE_DIR}/src/engine/cpu/gsc")
set(gsc_format "${CMAKE_CURRENT_LIST_DIR}/formats")
set(gsc_cli "${CMAKE_SOURCE_DIR}/src/frontends/cli")
add_library(mica_spd2 STATIC
    "${spd2}/bytes.cpp" "${spd2}/packet.cpp" "${spd2}/codec.cpp"
    "${spd2}/palette.cpp" "${spd2}/fit.cpp" "${spd2}/predict.cpp" "${spd2}/mpr1.cpp")
target_link_libraries(mica_spd2 PRIVATE mica_zlib)
set(MICA_SPD2_SIMD "AUTO" CACHE STRING "SPD2 CPU predictor kernel: AUTO, SCALAR, or NATIVE")
set_property(CACHE MICA_SPD2_SIMD PROPERTY STRINGS AUTO SCALAR NATIVE)
string(TOUPPER "${MICA_SPD2_SIMD}" mica_spd2_simd)
if(mica_spd2_simd STREQUAL "SCALAR")
    target_compile_definitions(mica_spd2 PUBLIC MICA_GSC_FORCE_SCALAR=1)
elseif(mica_spd2_simd STREQUAL "NATIVE")
    target_compile_definitions(mica_spd2 PUBLIC MICA_GSC_FORCE_NATIVE=1)
elseif(NOT mica_spd2_simd STREQUAL "AUTO")
    message(FATAL_ERROR "MICA_SPD2_SIMD must be AUTO, SCALAR, or NATIVE")
endif()
if(NOT WIN32)
    target_link_libraries(mica_spd2 PRIVATE Threads::Threads)
endif()

add_library(mica_gsc STATIC
    "${gsc_format}/gsc1.cpp" "${gsc_format}/png.cpp" "${spd2}/png.cpp"
    "${gsc_format}/gpb1.cpp" "${gsc_format}/gsc_source.cpp"
    "${gsc_format}/gsc_common_source.cpp" "${gsc_format}/gsc_tiff_source.cpp")
target_compile_definitions(mica_gsc PUBLIC MICA_GSC_CPU)
target_link_libraries(mica_gsc PRIVATE mica_spd2 mica_codecs mica_jpeg_exact ${mica_hash})
target_sources(shc PRIVATE "${gsc_cli}/gsc_commands.cpp")
target_sources(shpack PRIVATE "${gsc_cli}/gsc_commands.cpp" "${gsc_cli}/gsa_commands.cpp"
    "${gsc_format}/gsa1.cpp")
target_link_libraries(shc PRIVATE mica_gsc)
target_link_libraries(shpack PRIVATE mica_gsc mica_zstd)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    find_package(ICU REQUIRED COMPONENTS uc)
    target_link_libraries(shpack PRIVATE ICU::uc)
endif()
if(TARGET mica-bench)
    target_link_libraries(mica-bench PRIVATE mica_gsc)
endif()
if(BUILD_TESTING)
    include("${CMAKE_SOURCE_DIR}/tests/spd2/tests.cmake")
endif()
