set(spd2_tests "${CMAKE_CURRENT_LIST_DIR}")
add_executable(test_spd2_mpr1 "${spd2_tests}/../cpu/test_mpr1.cpp")
add_executable(test_spd2_vectors "${spd2_tests}/vectors.cpp")
add_executable(test_spd2_frames "${spd2_tests}/frames.cpp")
foreach(worker IN ITEMS test_spd2_mpr1 test_spd2_vectors test_spd2_frames)
    target_link_libraries(${worker} PRIVATE mica_spd2 mica_zlib)
endforeach()
add_test(NAME spd2_mpr1 COMMAND test_spd2_mpr1)
add_test(NAME spd2_vectors COMMAND "${Python3_EXECUTABLE}" -B -X utf8
    "${spd2_tests}/../cuda/byte_reference.py" "$<TARGET_FILE:test_spd2_vectors>")
add_test(NAME spd2_frames COMMAND "${Python3_EXECUTABLE}" -B -X utf8
    "${spd2_tests}/test_frames.py" "$<TARGET_FILE:test_spd2_frames>")
set_tests_properties(spd2_vectors spd2_frames spd2_mpr1 PROPERTIES TIMEOUT 300)
add_test(NAME spd2_cli COMMAND "${Python3_EXECUTABLE}" -B -X utf8
    "${spd2_tests}/test_cli.py" "$<TARGET_FILE:shc>" "$<TARGET_FILE:shpack>")
set_tests_properties(spd2_cli PROPERTIES TIMEOUT 420)
if(MICA_BUILD_CUDA AND (WIN32 OR MICA_TEST_CUDA))
    add_test(NAME spd2_cpu_cuda COMMAND "${Python3_EXECUTABLE}" -B -X utf8
        "${spd2_tests}/test_cli.py" "$<TARGET_FILE:shc>" "$<TARGET_FILE:shpack>" --gpu cuda)
    set_tests_properties(spd2_cpu_cuda PROPERTIES TIMEOUT 600)
endif()
