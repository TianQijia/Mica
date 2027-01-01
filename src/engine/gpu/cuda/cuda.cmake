if(NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "MICA_BUILD_CUDA requires an x64 build.")
endif()

set(gsc "${CMAKE_CURRENT_LIST_DIR}")
set(gsc_out "${CMAKE_BINARY_DIR}/cuda")
set(gsc_cli "${CMAKE_SOURCE_DIR}/src/frontends/cli")
set(gsc_tests "${CMAKE_SOURCE_DIR}/tests/cuda")
# NVRTC compiles one translation unit. Order the supporting kernels ahead
# of their consumers. Header names are virtual includes, unique per module.
set(gsc_sources
    ../common/runtime/frame_layout.cuh ../common/runtime/math.cuh
    ../common/image/prediction.cuh ../common/image/wavefront.cuh ../common/image/palette.cuh
    ../common/entropy/bytes.cuh runtime/frame_scan_crc.cu
    image/tile_transform.cu image/palette_index.cu image/palette_rans.cu
    image/wavefront_rans.cu ../common/entropy/state_flush.cuh ../common/entropy/predictive_rans.cuh
    image/predictor_fit.cu
    image/probability_tables.cu
    entropy/lz_delta.cu entropy/byte_rans.cu
    ../common/runtime/png_layout.cuh ../common/png/forecast.cuh ../common/png/recipe.cuh
    png/inflate.cu png/block_scan.cu png/row_filters.cu
    png/match_predictor.cu png/recipe_encode.cu png/recipe_decode.cu png/pixel_io.cu)
list(TRANSFORM gsc_sources PREPEND "${gsc}/")
set(compiler "${CMAKE_SOURCE_DIR}/scripts/cuda-kernels.py")
set(MICA_CUDA_ARCHS "75;80;86;89;90;100;120" CACHE STRING "Native GPU architectures for the NVIDIA CLI")
set(modules "${gsc_out}/mica.ptx")
set(resources "301 RCDATA \"${gsc_out}/mica.ptx\"\n")
set(images "MICA_IMAGE(301, \"${gsc_out}/mica.ptx\")\n")
set(options)
if(NOT WIN32)
    list(APPEND options --cache "${CMAKE_BINARY_DIR}/tools")
endif()
list(REMOVE_DUPLICATES MICA_CUDA_ARCHS)
foreach(sm IN LISTS MICA_CUDA_ARCHS)
    if(NOT sm MATCHES "^(75|80|86|89|90|100|120)$")
        message(FATAL_ERROR "Unsupported CUDA target: ${sm}")
    endif()
    list(APPEND options --arch "${sm}")
    list(APPEND modules "${gsc_out}/sm_${sm}.cubin")
    math(EXPR rid "400 + ${sm}")
    string(APPEND resources "${rid} RCDATA \"${gsc_out}/sm_${sm}.cubin\"\n")
    string(APPEND images "MICA_IMAGE(${rid}, \"${gsc_out}/sm_${sm}.cubin\")\n")
endforeach()
add_custom_command(OUTPUT ${modules}
    COMMAND "${Python3_EXECUTABLE}" -B "${compiler}" --out "${gsc_out}" ${options} ${gsc_sources}
    DEPENDS "${compiler}" ${gsc_sources} VERBATIM)
file(MAKE_DIRECTORY "${gsc_out}")
if(WIN32)
    file(GENERATE OUTPUT "${gsc_out}/kernels.rc" CONTENT "${resources}")
    set_source_files_properties("${gsc_out}/kernels.rc" PROPERTIES OBJECT_DEPENDS "${modules}")
    add_library(mica_cuda_resources OBJECT "${gsc_out}/kernels.rc")
else()
    enable_language(ASM)
    file(GENERATE OUTPUT "${gsc_out}/cuda_images.inc" CONTENT "${images}")
    set_source_files_properties("${gsc}/runtime/linux_images.S" PROPERTIES OBJECT_DEPENDS "${modules}")
    add_library(mica_cuda_resources OBJECT "${gsc}/runtime/linux_images.S" "${gsc}/runtime/linux_images.cpp")
    target_include_directories(mica_cuda_resources PRIVATE "${gsc_out}")
endif()
add_library(mica_cuda STATIC
    "${gsc}/../common/formats/gsc1.cpp" "${gsc}/../common/formats/png.cpp" "${gsc}/../common/formats/mpr1.cpp"
    "${gsc}/../common/formats/gpb1.cpp" "${gsc}/../common/formats/gsc_source.cpp"
    "${gsc}/../common/formats/gsc_common_source.cpp" "${gsc}/../common/formats/gsc_tiff_source.cpp")
target_compile_definitions(mica_cuda PUBLIC MICA_CUDA)
target_link_libraries(mica_cuda PRIVATE mica_codecs mica_jpeg_exact ${mica_hash} ${CMAKE_DL_LIBS})
function(mica_cuda_cli target)
    target_link_libraries(${target} PRIVATE mica_cuda)
    target_sources(${target} PRIVATE $<TARGET_OBJECTS:mica_cuda_resources>)
endfunction()
mica_cuda_cli(shc)
mica_cuda_cli(shpack)
target_sources(shc PRIVATE "${gsc_cli}/gsc_commands.cpp")
target_sources(shpack PRIVATE
    "${gsc_cli}/gsc_commands.cpp" "${gsc_cli}/gsa_commands.cpp"
    "${gsc}/../common/formats/gsa1.cpp")
target_link_libraries(shpack PRIVATE mica_zstd)
if(NOT WIN32)
    find_package(ICU REQUIRED COMPONENTS uc)
    target_link_libraries(shpack PRIVATE ICU::uc)
endif()
if(TARGET mica-bench)
    mica_cuda_cli(mica-bench)
endif()
if(BUILD_TESTING AND (WIN32 OR MICA_TEST_CUDA))
    add_executable(test_cuda "${gsc_tests}/roundtrip.cpp")
    mica_cuda_cli(test_cuda)
    target_link_libraries(test_cuda PRIVATE mica_zlib)
    add_test(NAME cuda_native COMMAND "$<TARGET_FILE:test_cuda>")
    add_test(NAME cuda_device_check COMMAND "$<TARGET_FILE:shc>" --cuda-check)
    add_test(NAME cuda_archive_check COMMAND "$<TARGET_FILE:shpack>" --cuda-check)
    set_tests_properties(cuda_device_check cuda_archive_check PROPERTIES ENVIRONMENT
        "MICA_GPU=nvidia;MICA_CUDA_MEMORY_MIB=256" TIMEOUT 120)
    set_tests_properties(cuda_native PROPERTIES ENVIRONMENT "MICA_GPU=nvidia" TIMEOUT 300)
    add_test(NAME cuda_reference COMMAND "${Python3_EXECUTABLE}" -B -X utf8
             "${gsc_tests}/byte_reference.py" "$<TARGET_FILE:test_cuda>")
    set_tests_properties(cuda_reference PROPERTIES ENVIRONMENT "MICA_GPU=nvidia" TIMEOUT 300)
    add_test(NAME cuda_png COMMAND "${Python3_EXECUTABLE}" -B -X utf8
             "${gsc_tests}/png_roundtrip.py" "$<TARGET_FILE:test_cuda>")
    add_test(NAME cuda_archive COMMAND "${Python3_EXECUTABLE}" -B -X utf8
             "${gsc_tests}/test_archive.py" "$<TARGET_FILE:shpack>")
    add_test(NAME cuda_archive_png COMMAND "${Python3_EXECUTABLE}" -B -X utf8
             "${gsc_tests}/test_archive_png.py" "$<TARGET_FILE:shpack>")
    add_test(NAME cuda_tiff_native COMMAND "${Python3_EXECUTABLE}" -B -X utf8
             "${gsc_tests}/test_tiff_native.py" "$<TARGET_FILE:shc>" "$<TARGET_FILE:shpack>" --cpu-ordinary)
    set_tests_properties(cuda_tiff_native PROPERTIES ENVIRONMENT "MICA_GPU=nvidia" TIMEOUT 360)
    add_test(NAME cuda_archive_fast COMMAND "${Python3_EXECUTABLE}" -B -X utf8
             "${gsc_tests}/test_archive_fast.py" "$<TARGET_FILE:shpack>")
    add_test(NAME cuda_image_reference COMMAND "${Python3_EXECUTABLE}" -B -X utf8
             "${gsc_tests}/image_reference.py" "$<TARGET_FILE:shc>")
    add_test(NAME cuda_interop COMMAND "${Python3_EXECUTABLE}" -B -X utf8
             "${gsc_tests}/test_interop.py" "$<TARGET_FILE:shc>" "$<TARGET_FILE:shpack>")
    add_test(NAME cuda_batch COMMAND "${Python3_EXECUTABLE}" -B -X utf8
             "${gsc_tests}/test_batch_cli.py" "$<TARGET_FILE:shc>")
    add_test(NAME cuda_cpu_mixed_documents COMMAND "${Python3_EXECUTABLE}" -B -X utf8
             "${gsc_tests}/test_cpu_mixed_documents.py" "$<TARGET_FILE:shpack>")
    add_test(NAME cuda_cpu_ordinary COMMAND "${Python3_EXECUTABLE}" -B -X utf8
             "${gsc_tests}/test_cpu_ordinary.py" "$<TARGET_FILE:shpack>")
    add_test(NAME cuda_common_sources COMMAND "${Python3_EXECUTABLE}" -B -X utf8
             "${gsc_tests}/test_common_sources.py" "$<TARGET_FILE:shc>" --archive "$<TARGET_FILE:shpack>")
    add_test(NAME cuda_source_exact COMMAND "${Python3_EXECUTABLE}" -B -X utf8
             "${gsc_tests}/test_source_exact.py" "$<TARGET_FILE:shc>")
    set_tests_properties(cuda_png cuda_archive cuda_archive_png cuda_archive_fast cuda_image_reference cuda_interop cuda_batch cuda_source_exact cuda_common_sources cuda_cpu_ordinary cuda_cpu_mixed_documents
        PROPERTIES ENVIRONMENT "MICA_GPU=nvidia" TIMEOUT 300)
endif()
