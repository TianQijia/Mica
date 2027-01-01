set(viewer_tests "${CMAKE_CURRENT_LIST_DIR}")
add_executable(test_gsa_viewer "${viewer_tests}/gsa_viewer.cpp")
target_link_libraries(test_gsa_viewer PRIVATE mica_viewer)
add_executable(test_gsc_viewer "${viewer_tests}/gsc_viewer.cpp")
target_link_libraries(test_gsc_viewer PRIVATE mica_gsc)
add_executable(test_viewer_lifetime "${viewer_tests}/viewer_lifetime.cpp")
target_link_libraries(test_viewer_lifetime PRIVATE mica_viewer)
if(WIN32)
    target_link_libraries(test_viewer_lifetime PRIVATE psapi)
endif()
set(viewer_backends cpu)
if(MICA_BUILD_CUDA AND (WIN32 OR MICA_TEST_CUDA))
    list(APPEND viewer_backends cuda)
endif()
foreach(backend IN LISTS viewer_backends)
    add_test(NAME viewer_adaptive_png_${backend} COMMAND "${Python3_EXECUTABLE}" -B -X utf8
        "${viewer_tests}/test_adaptive_png.py" "$<TARGET_FILE:mica>" --backend "${backend}")
    set_tests_properties(viewer_adaptive_png_${backend} PROPERTIES TIMEOUT 120)
    add_test(NAME viewer_budget_png_${backend} COMMAND "${Python3_EXECUTABLE}" -B -X utf8
        "${viewer_tests}/test_budget_png_probe.py" "$<TARGET_FILE:mica>" --backend "${backend}")
    set_tests_properties(viewer_budget_png_${backend} PROPERTIES TIMEOUT 120)
    add_test(NAME viewer_parallel_${backend} COMMAND "${Python3_EXECUTABLE}" -B -X utf8
        "${viewer_tests}/test_parallel_verification.py" "$<TARGET_FILE:mica>" --backend "${backend}")
    set_tests_properties(viewer_parallel_${backend} PROPERTIES TIMEOUT 240)
    add_test(NAME viewer_${backend} COMMAND "${Python3_EXECUTABLE}" -B -X utf8
        "${viewer_tests}/test_viewer.py" "$<TARGET_FILE:shc>" "$<TARGET_FILE:test_gsa_viewer>"
        "$<TARGET_FILE:test_gsc_viewer>" "${backend}" "$<TARGET_FILE:test_viewer_lifetime>")
    add_test(NAME mica_cli_${backend} COMMAND "${Python3_EXECUTABLE}" -B -X utf8
        "${viewer_tests}/mica_cli.py" "$<TARGET_FILE:mica>" "$<TARGET_FILE:shc>"
        "$<TARGET_FILE:shpack>" --backend "${backend}")
    set_tests_properties(viewer_${backend} mica_cli_${backend} PROPERTIES TIMEOUT 240)
endforeach()
