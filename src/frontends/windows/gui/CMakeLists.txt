add_library(mica_windows_ui STATIC window.cpp runner.cpp)
target_link_libraries(mica_windows_ui PUBLIC
    mica_gpu comctl32 ole32 uuid shell32 shlwapi gdi32 gdiplus user32)

function(mica_gui app name cli)
    set(target mica_${app}_gui)
    add_executable(${target} WIN32 ${app}.cpp $<TARGET_OBJECTS:mica_${app}_resources>)
    target_link_libraries(${target} PRIVATE mica_windows_ui)
    if(MINGW)
        target_link_options(${target} PRIVATE -municode)
    endif()
    add_dependencies(${target} ${cli})
    set_target_properties(${target} PROPERTIES OUTPUT_NAME "Mica ${name}")
endfunction()

mica_gui(studio Studio shc)
mica_gui(archive Archive shpack)
target_link_libraries(mica_studio_gui PRIVATE mica_studio)
