# Toolchain selection must precede project(). Respect presets and explicit paths.
if(CMAKE_HOST_WIN32 AND DEFINED ENV{VCPKG_ROOT}
   AND NOT CMAKE_TOOLCHAIN_FILE AND NOT DEFINED ENV{CMAKE_TOOLCHAIN_FILE})
    file(TO_CMAKE_PATH "$ENV{VCPKG_ROOT}" vcpkg_root)
    if(NOT VCPKG_OVERLAY_TRIPLETS AND IS_DIRECTORY "${CMAKE_CURRENT_LIST_DIR}/../vcpkg/triplets")
        set(VCPKG_OVERLAY_TRIPLETS "${CMAKE_CURRENT_LIST_DIR}/../vcpkg/triplets"
            CACHE PATH "Canopy vcpkg overlay triplets")
    endif()
    if(NOT VCPKG_OVERLAY_PORTS AND IS_DIRECTORY "${CMAKE_CURRENT_LIST_DIR}/../vcpkg/overlays")
        set(VCPKG_OVERLAY_PORTS "${CMAKE_CURRENT_LIST_DIR}/../vcpkg/overlays"
            CACHE PATH "Canopy vcpkg overlay ports")
    endif()
    if(NOT VCPKG_TARGET_TRIPLET AND EXISTS "${CMAKE_CURRENT_LIST_DIR}/../vcpkg/triplets/x64-windows-canopy.cmake")
        set(VCPKG_TARGET_TRIPLET "x64-windows-canopy" CACHE STRING "Canopy vcpkg target triplet")
    endif()
    set(CMAKE_TOOLCHAIN_FILE "${vcpkg_root}/scripts/buildsystems/vcpkg.cmake"
        CACHE FILEPATH "vcpkg toolchain")
    set(X_VCPKG_APPLOCAL_DEPS_INSTALL ON CACHE BOOL "Install runtime dependencies")
endif()

function(canopy_target target)
    get_target_property(kind ${target} TYPE)
    if(MSVC)
        target_compile_options(${target} PRIVATE
            /utf-8 /W4 /Zc:inline
            $<$<CONFIG:Release>:/O2 /Ob3 /Gw>)
        set_target_properties(${target} PROPERTIES
            INTERPROCEDURAL_OPTIMIZATION_RELEASE TRUE)
        if(kind STREQUAL "EXECUTABLE" OR kind STREQUAL "SHARED_LIBRARY" OR kind STREQUAL "MODULE_LIBRARY")
            target_link_options(${target} PRIVATE
                $<$<CONFIG:Release>:/OPT:REF /OPT:ICF>)
        endif()
    else()
        target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic)
    endif()
    if(WIN32)
        target_compile_definitions(${target} PRIVATE WINVER=0x0A00 _WIN32_WINNT=0x0A00 NOMINMAX)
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
