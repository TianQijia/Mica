set(tests "${CMAKE_CURRENT_LIST_DIR}")
# Keep assertions active when exercising the Release builds.
add_compile_options("$<$<COMPILE_LANGUAGE:C,CXX>:-UNDEBUG>")
add_executable(test_windows_paths "${tests}/windows/test_paths.cpp")
add_test(NAME windows_paths COMMAND "$<TARGET_FILE:test_windows_paths>")
add_executable(shc_example src/decoder/example.c)
target_link_libraries(shc_example PRIVATE shc_decoder)
target_link_options(shc_example PRIVATE -municode)
add_executable(test_convert "${tests}/integration/test_convert.cpp")
target_link_libraries(test_convert PRIVATE mica_input)
add_executable(jxl_fixture "${tests}/integration/jxl_fixture.cpp")
target_link_libraries(jxl_fixture PRIVATE mica_jxl)
# The C client deliberately has no application manifest, like consumers
# of the SDK on machines using a local ANSI code page.
target_sources(test_convert PRIVATE $<TARGET_OBJECTS:mica_studio_resources>)
add_executable(test_predict "${tests}/archive/test_predict.cpp"
    ${archive}/layers/layers.cpp ${archive}/layers/tiles.cpp)
add_executable(test_formats "${tests}/archive/test_formats.cpp"
    ${recipe_sources})
target_compile_definitions(test_formats PRIVATE SHP_PNG_NG)
target_link_libraries(test_formats PRIVATE mica_png mica_webp mica_zng mica_codecs)
add_executable(test_jpeg_exact "${tests}/archive/test_jpeg_exact.cpp" ${archive}/formats/jpeg_exact.cpp)
target_link_libraries(test_jpeg_exact PRIVATE mica_codecs)
add_executable(test_gsc_tiff_layout "${tests}/gpu/gsc_tiff_layout.cpp")
add_test(NAME gsc_tiff_layout COMMAND "${Python3_EXECUTABLE}" -B -X utf8
         "${tests}/cuda/test_tiff_native.py" --host-parser "$<TARGET_FILE:test_gsc_tiff_layout>")
add_executable(test_gsc_png_metadata "${tests}/gpu/gsc_png_metadata.cpp")
add_test(NAME gsc_png_metadata COMMAND "$<TARGET_FILE:test_gsc_png_metadata>")
add_executable(test_gsc_png_export "${tests}/gpu/gsc_png_export.cpp")
target_link_libraries(test_gsc_png_export PRIVATE mica_zlib)
add_test(NAME gsc_png_export COMMAND "$<TARGET_FILE:test_gsc_png_export>")
add_executable(test_gsc_source_layout "${tests}/gpu/gsc_source_layout.cpp")
add_test(NAME gsc_source_layout COMMAND "$<TARGET_FILE:test_gsc_source_layout>")
add_executable(test_mgd "${tests}/gpu/test_mgd.cpp")
target_link_libraries(test_mgd PRIVATE mica_codecs)
foreach(test predict formats jpeg_exact mgd)
    add_test(NAME ${test} COMMAND "$<TARGET_FILE:test_${test}>")
endforeach()
if(MICA_BUILD_TOOLS)
    add_executable(test_gpu "${tests}/gpu/test_gpu.cpp")
    target_link_libraries(test_gpu PRIVATE mica_gpu)
    add_test(NAME gpu COMMAND "$<TARGET_FILE:test_gpu>")
    add_test(NAME windows_archive COMMAND "${Python3_EXECUTABLE}" -X utf8
             "${tests}/integration/test_windows_archive.py" "$<TARGET_FILE:shpack>")
    add_test(NAME windows_studio COMMAND "${Python3_EXECUTABLE}" -X utf8
             "${tests}/windows/test_roundtrip.py" "$<TARGET_FILE_DIR:shc>" --gpu auto)
    if(MICA_BUILD_GUI)
        add_test(NAME windows_gui COMMAND "${Python3_EXECUTABLE}" -X utf8
                 "${tests}/windows/test_gui.py"
                 "$<TARGET_FILE:mica_studio_gui>" "$<TARGET_FILE:mica_archive_gui>" "${CMAKE_BINARY_DIR}")
        set_tests_properties(windows_gui PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 180)
    endif()
    set(suite commands convert parity menu nested optimize archive_edges)
    # ctypes can only load a DLL matching its own process architecture.
    execute_process(COMMAND "${Python3_EXECUTABLE}" -c "import struct;print(struct.calcsize('P'))"
                    OUTPUT_VARIABLE python_width OUTPUT_STRIP_TRAILING_WHITESPACE)
    if(python_width EQUAL CMAKE_SIZEOF_VOID_P)
        list(APPEND suite shc)
    endif()
    foreach(name IN LISTS suite)
        add_test(NAME ${name} COMMAND "${Python3_EXECUTABLE}" -X utf8 "${tests}/integration/test_${name}.py")
        set_tests_properties(${name} PROPERTIES ENVIRONMENT
            "PYTHONUTF8=1;SHC_CLI=$<TARGET_FILE:shc>;SHPACK_CLI=$<TARGET_FILE:shpack>;SHC_LIB=$<TARGET_FILE:shc_decoder>;MICA_TEST_CONVERT=$<TARGET_FILE:test_convert>;MICA_JXL_FIXTURE=$<TARGET_FILE:jxl_fixture>")
    endforeach()
endif()
