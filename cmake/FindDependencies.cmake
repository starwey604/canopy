find_package(Threads REQUIRED)

find_package(nlohmann_json CONFIG QUIET)
if(NOT TARGET nlohmann_json::nlohmann_json)
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(JSON REQUIRED IMPORTED_TARGET nlohmann_json)
    add_library(nlohmann_json::nlohmann_json ALIAS PkgConfig::JSON)
endif()

if(CANOPY_BUILD_GUI)
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(GTKMM REQUIRED IMPORTED_TARGET gtkmm-4.0>=4.10 gtk4>=4.14)
    if(WIN32)
        get_target_property(gtk_includes PkgConfig::GTKMM INTERFACE_INCLUDE_DIRECTORIES)
        foreach(dir IN LISTS gtk_includes)
            if(NOT IS_DIRECTORY "${dir}")
                list(REMOVE_ITEM gtk_includes "${dir}")
            endif()
        endforeach()
        set_property(TARGET PkgConfig::GTKMM PROPERTY INTERFACE_INCLUDE_DIRECTORIES "${gtk_includes}")
    endif()
    find_program(GLIB_COMPILE_RESOURCES glib-compile-resources
        HINTS "${VCPKG_INSTALLED_DIR}/${VCPKG_HOST_TRIPLET}/tools/glib"
              "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/tools/glib"
        REQUIRED)
endif()
