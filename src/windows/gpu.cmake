# Compile Shader Model 5 on the Windows build machine. Only this small build
# tool uses d3dcompiler_47. The shipped binaries embed the bytecode.
add_executable(mica_hlsl "${CMAKE_CURRENT_LIST_DIR}/gpu_compile.cpp")
target_link_libraries(mica_hlsl PRIVATE d3dcompiler)
if(MINGW)
    target_link_options(mica_hlsl PRIVATE -municode)
endif()
set_target_properties(mica_hlsl PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/tools")
set(mica_shaders "${CMAKE_CURRENT_BINARY_DIR}/gpu_shaders.inc")
add_custom_command(
    OUTPUT "${mica_shaders}"
    COMMAND "$<TARGET_FILE:mica_hlsl>" "${CMAKE_CURRENT_LIST_DIR}" "${mica_shaders}"
    DEPENDS mica_hlsl
        "${CMAKE_CURRENT_LIST_DIR}/gpu_delta.hlsl"
        "${CMAKE_CURRENT_LIST_DIR}/gpu_fit.hlsl"
        "${CMAKE_CURRENT_LIST_DIR}/gpu_infer.hlsl"
        "${CMAKE_CURRENT_LIST_DIR}/gpu_zstd.hlsl"
        "${CMAKE_CURRENT_LIST_DIR}/../archive/gpu_zstd_match.inc"
    VERBATIM)
add_library(mica_gpu STATIC "${CMAKE_CURRENT_LIST_DIR}/gpu_windows.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/../archive/gpu_zstd.cpp" "${mica_shaders}")
target_include_directories(mica_gpu PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
target_link_libraries(mica_gpu PRIVATE d3d11 dxgi user32 mica_zstd)
target_compile_definitions(mica_gpu INTERFACE SHP_ZSTD_D3D11)

if(BUILD_TESTING)
    add_executable(test_gpu_windows "${CMAKE_CURRENT_LIST_DIR}/tests/test_gpu_windows.cpp"
        "${CMAKE_CURRENT_LIST_DIR}/../image/native/pyramid.cpp")
    target_compile_definitions(test_gpu_windows PRIVATE SH_D3D11)
    target_link_libraries(test_gpu_windows PRIVATE mica_gpu)
    foreach(card auto nvidia amd intel cpu invalid)
        add_test(NAME d3d11_${card} COMMAND test_gpu_windows ${card})
        set_tests_properties(d3d11_${card} PROPERTIES
            WORKING_DIRECTORY "${CMAKE_CURRENT_LIST_DIR}/../.."
            ENVIRONMENT "MICA_GPU=${card}"
            SKIP_RETURN_CODE 77)
    endforeach()
endif()
