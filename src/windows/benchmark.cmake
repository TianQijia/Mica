# Compile the same benchmark translation unit as the Mac worker, including
# core.cpp for access to the in-memory encode, wrap and verify functions.
# Link the static Studio archive for its other objects (pyramid and archive).
set(worker "${CMAKE_SOURCE_DIR}/scripts/benchmarks/image.mm")
set_source_files_properties("${worker}" PROPERTIES LANGUAGE CXX)
add_executable(mica-bench "${worker}")
target_compile_definitions(mica-bench PRIVATE SH_D3D11)
target_include_directories(mica-bench PRIVATE "${CMAKE_BINARY_DIR}")
target_link_libraries(mica-bench PRIVATE mica_studio)
if(BUILD_TESTING)
    add_test(NAME benchmark_fixture
        COMMAND "${CMAKE_COMMAND}" -E env "SHC_CLI=$<TARGET_FILE:shc>"
                "SHPACK_CLI=$<TARGET_FILE:shpack>" "MICA_BENCH=$<TARGET_FILE:mica-bench>"
                "PYTHONUTF8=1" "${Python3_EXECUTABLE}" -B
                "${CMAKE_SOURCE_DIR}/scripts/benchmarks/check.py")
endif()
