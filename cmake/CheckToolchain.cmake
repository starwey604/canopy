# Toolchain selection must precede project(). Respect presets and explicit paths.
if(CMAKE_HOST_WIN32 AND DEFINED ENV{VCPKG_ROOT}
   AND NOT CMAKE_TOOLCHAIN_FILE AND NOT DEFINED ENV{CMAKE_TOOLCHAIN_FILE})
    file(TO_CMAKE_PATH "$ENV{VCPKG_ROOT}" vcpkg_root)
    set(CMAKE_TOOLCHAIN_FILE "${vcpkg_root}/scripts/buildsystems/vcpkg.cmake"
        CACHE FILEPATH "vcpkg toolchain")
    set(X_VCPKG_APPLOCAL_DEPS_INSTALL ON CACHE BOOL "Install runtime dependencies")
endif()

function(canopy_target target)
    if(MSVC)
        target_compile_options(${target} PRIVATE /utf-8 /W4)
    else()
        target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic)
    endif()
    if(WIN32)
        target_compile_definitions(${target} PRIVATE WINVER=0x0A00 _WIN32_WINNT=0x0A00 NOMINMAX)
        get_target_property(kind ${target} TYPE)
        if(kind STREQUAL "EXECUTABLE")
            # pkg-config targets may supply no runtime DLLs. vcpkg applocal handles those.
            set(dlls "$<TARGET_RUNTIME_DLLS:${target}>")
            add_custom_command(TARGET ${target} POST_BUILD
                COMMAND "${CMAKE_COMMAND}" -E "$<IF:$<BOOL:${dlls}>,copy_if_different,true>"
                        "${dlls}" "$<$<BOOL:${dlls}>:$<TARGET_FILE_DIR:${target}>>"
                COMMAND_EXPAND_LISTS VERBATIM)
        endif()
    endif()
endfunction()
