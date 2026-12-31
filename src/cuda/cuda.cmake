if(NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "MICA_BUILD_CUDA supports x64 Windows only.")
endif()

set(gsc "${CMAKE_CURRENT_LIST_DIR}")
set(gsc_out "${CMAKE_BINARY_DIR}/cuda")
set(gsc_sources frame.cu image.cu palette.cu pal_ans.cu predict.cu model_pack.cu lz.cu entropy.cu
    png.cu scan.cu filter.cu png_predict.cu png_recipe.cu png_replay.cu picture.cu)
list(TRANSFORM gsc_sources PREPEND "${gsc}/")
set(compiler "${CMAKE_SOURCE_DIR}/scripts/cuda-kernels.py")
add_custom_command(OUTPUT "${gsc_out}/mica.ptx" "${gsc_out}/mica.cubin"
    COMMAND "${Python3_EXECUTABLE}" -B "${compiler}" --out "${gsc_out}" ${gsc_sources}
    DEPENDS "${compiler}" ${gsc_sources} VERBATIM)
file(MAKE_DIRECTORY "${gsc_out}")
file(WRITE "${gsc_out}/kernels.rc"
    "301 RCDATA \"${gsc_out}/mica.ptx\"\n302 RCDATA \"${gsc_out}/mica.cubin\"\n")
set_source_files_properties("${gsc_out}/kernels.rc" PROPERTIES OBJECT_DEPENDS
    "${gsc_out}/mica.ptx;${gsc_out}/mica.cubin")
add_library(mica_cuda_resources OBJECT "${gsc_out}/kernels.rc")
add_library(mica_cuda STATIC "${gsc}/codec.cpp" "${gsc}/png_codec.cpp"
    "${gsc}/picture.cpp" "${gsc}/png_file.cpp")
target_compile_definitions(mica_cuda PUBLIC MICA_CUDA)
target_link_libraries(mica_cuda PRIVATE mica_codecs)
function(mica_cuda_cli target)
    target_link_libraries(${target} PRIVATE mica_cuda)
    target_sources(${target} PRIVATE $<TARGET_OBJECTS:mica_cuda_resources>)
endfunction()
mica_cuda_cli(shc)
mica_cuda_cli(shpack)
target_sources(shc PRIVATE "${gsc}/cli.cpp")
target_sources(shpack PRIVATE "${gsc}/cli.cpp" "${gsc}/archive.cpp" "${gsc}/archive_png.cpp")
target_compile_definitions(shpack PRIVATE MICA_CUDA_PNG)
if(TARGET mica-bench)
    mica_cuda_cli(mica-bench)
endif()
if(BUILD_TESTING)
    add_executable(test_cuda "${gsc}/tests/roundtrip.cpp")
    mica_cuda_cli(test_cuda)
    target_link_libraries(test_cuda PRIVATE mica_zlib)
    add_test(NAME cuda_native COMMAND "$<TARGET_FILE:test_cuda>")
    set_tests_properties(cuda_native PROPERTIES ENVIRONMENT "MICA_GPU=nvidia" TIMEOUT 300)
    add_test(NAME cuda_reference COMMAND "${Python3_EXECUTABLE}" -B -X utf8
             "${gsc}/tests/reference.py" "$<TARGET_FILE:test_cuda>")
    set_tests_properties(cuda_reference PROPERTIES ENVIRONMENT "MICA_GPU=nvidia" TIMEOUT 300)
    add_test(NAME cuda_png COMMAND "${Python3_EXECUTABLE}" -B -X utf8
             "${gsc}/tests/png_roundtrip.py" "$<TARGET_FILE:test_cuda>")
    add_test(NAME cuda_archive COMMAND "${Python3_EXECUTABLE}" -B -X utf8
             "${gsc}/tests/test_archive.py" "$<TARGET_FILE:shpack>")
    add_test(NAME cuda_archive_png COMMAND "${Python3_EXECUTABLE}" -B -X utf8
             "${gsc}/tests/test_archive_png.py" "$<TARGET_FILE:shpack>")
    add_test(NAME cuda_image_reference COMMAND "${Python3_EXECUTABLE}" -B -X utf8
             "${gsc}/tests/image_reference.py" "$<TARGET_FILE:shc>")
    set_tests_properties(cuda_png cuda_archive cuda_archive_png cuda_image_reference
        PROPERTIES ENVIRONMENT "MICA_GPU=nvidia" TIMEOUT 300)
endif()
