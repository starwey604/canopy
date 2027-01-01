cmake_minimum_required(VERSION 3.25)
include(cmake/CheckToolchain.cmake)
project(Canopy VERSION 0.1.0 LANGUAGES C CXX)
include(cmake/MsvcShowIncludes.cmake)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(CANOPY_BUILD_GUI "Build the GTKmm workbench" ON)
option(CANOPY_BUILD_TESTS "Build Canopy tests" ON)
option(CANOPY_BUILD_UI_TESTS "Include GTK tests when building the GUI and tests" ON)
option(CANOPY_ENABLE_VIRTUAL_ADAPTERS "Include virtual demo adapters in the workbench" OFF)
set(CANOPY_HAS_VIRTUAL_BACKEND OFF)
if(CANOPY_ENABLE_VIRTUAL_ADAPTERS OR CANOPY_BUILD_TESTS)
    set(CANOPY_HAS_VIRTUAL_BACKEND ON)
endif()

set(CANOPY_ASTRIAL_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../astrial" CACHE PATH "Astrial source checkout")
set(CANOPY_WIRELINK_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../wirelink" CACHE PATH "Wirelink source checkout")
set(CANOPY_WISP_EXT_SCHEMA "${CMAKE_CURRENT_SOURCE_DIR}/protocols/wisp_ext.wl" CACHE FILEPATH "WispCAN schema")

include(FetchContent)
FetchContent_Declare(OnePID
    GIT_REPOSITORY https://github.com/RoboMaster-DLMU-CONE/OnePID.git
    GIT_TAG 513b95a148fa1cf48ec346e2fe27bd6780a5b942
    GIT_SHALLOW TRUE
    EXCLUDE_FROM_ALL)
FetchContent_MakeAvailable(OnePID)

include(cmake/FindDependencies.cmake)
if(NOT WIRELINK_WLC_EXECUTABLE)
    find_program(canopy_wlc wlc HINTS
        "${CMAKE_CURRENT_SOURCE_DIR}/../wlc/target/release"
        "${CMAKE_CURRENT_SOURCE_DIR}/../wlc/target/debug"
        NO_CMAKE_FIND_ROOT_PATH NO_CACHE REQUIRED)
    set(WIRELINK_WLC_EXECUTABLE "${canopy_wlc}" CACHE FILEPATH "Host WLC compiler" FORCE)
endif()

set(CANOPY_WISPCAN_SDK_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../wispcan-sdk" CACHE PATH "wispcan-sdk source checkout")
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
set(ASTRIAL_ENABLE_USB ON CACHE STRING "Build Astrial USB" FORCE)
foreach(feature IN ITEMS BUILD_TESTS BUILD_EXAMPLES BUILD_HIL INSTALL ENABLE_IPO)
    set(ASTRIAL_${feature} OFF CACHE BOOL "Unused by Canopy" FORCE)
endforeach()
foreach(feature IN ITEMS INSTALL BUILD_EXAMPLES BUILD_UDP_ADAPTER BUILD_ASTRIAL_ADAPTER
        BUILD_ASTRIAL_USB_ADAPTER BUILD_SPI_ADAPTER BUILD_BENCHMARKS BUILD_FUZZERS BUILD_PACKET_TOOLS)
    set(WIRELINK_${feature} OFF CACHE BOOL "Unused by Canopy" FORCE)
endforeach()
set(WIRELINK_BUILD_USB_CTRL_ADAPTER ON CACHE BOOL "EP0 transport" FORCE)
set(WIRELINK_BUILD_CPP_BINDINGS ON CACHE BOOL "Host sessions" FORCE)
if(EXISTS "${CANOPY_WISPCAN_SDK_DIR}/CMakeLists.txt")
    foreach(feature IN ITEMS PYTHON TESTS EXAMPLES)
        set(WISPCAN_BUILD_${feature} OFF CACHE BOOL "Unused by Canopy" FORCE)
    endforeach()
    set(WISPCAN_ASTRIAL_DIR "${CANOPY_ASTRIAL_DIR}" CACHE PATH "Shared Astrial checkout" FORCE)
    set(WISPCAN_WIRELINK_DIR "${CANOPY_WIRELINK_DIR}" CACHE PATH "Shared Wirelink checkout" FORCE)
    # The SDK owns its dependencies; promote package imports for sibling consumers.
    set(CMAKE_FIND_PACKAGE_TARGETS_GLOBAL TRUE)
    add_subdirectory("${CANOPY_WISPCAN_SDK_DIR}" wispcan_sdk EXCLUDE_FROM_ALL)
else()
    find_package(wispcan CONFIG REQUIRED)
endif()
if(NOT TARGET astrial::usb)
    if(IS_DIRECTORY "${CANOPY_ASTRIAL_DIR}")
        add_subdirectory("${CANOPY_ASTRIAL_DIR}" astrial EXCLUDE_FROM_ALL)
    else()
        find_package(astrial CONFIG REQUIRED COMPONENTS usb serial)
    endif()
endif()
if(NOT TARGET Wirelink::cpp_usb_ctrl)
    if(IS_DIRECTORY "${CANOPY_WIRELINK_DIR}")
        add_subdirectory("${CANOPY_WIRELINK_DIR}" wirelink EXCLUDE_FROM_ALL)
    else()
        find_package(Wirelink CONFIG REQUIRED COMPONENTS cpp_usb_ctrl)
    endif()
endif()

wirelink_wlc_generate(TARGET canopy_wisp_protocol SCHEMA "${CANOPY_WISP_EXT_SCHEMA}" ALL_NODES)
# Keep static handler definitions in the same archive as their callers. A codec-only
# consumer must also resolve every device hook on single-pass static linkers.
target_sources(canopy_wisp_protocol PRIVATE src/core/wisp_device_hooks.cpp)
target_include_directories(canopy_wisp_protocol PUBLIC include)
canopy_target(canopy_wisp_protocol)

set(profile "${CMAKE_CURRENT_SOURCE_DIR}/assets/profiles/damiao_dm4310.json")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${profile}")
file(READ "${profile}" DM4310_JSON)
configure_file(cmake/dm4310.h.in generated/dm4310.h @ONLY)
add_library(canopy_core STATIC
    src/core/version.cpp
    src/core/session.cpp
    src/core/telemetry.cpp
    src/devices/registry.cpp
    src/devices/dji_rm/dji_driver.cpp
    src/devices/lingkong/lingkong_codec.cpp
    src/devices/lingkong/lingkong_driver.cpp
    src/devices/cubemars/cubemars_codec.cpp
    src/devices/cubemars/cubemars_driver.cpp
    src/devices/robstride/robstride_codec.cpp
    src/devices/robstride/robstride_driver.cpp
    src/devices/damiao/damiao_driver.cpp
    src/core/astrial_usb_transport.cpp
    src/core/socketcan_backend.cpp
    src/core/slcan_backend.cpp
    src/core/gs_usb_client.cpp
    src/core/wisp_ext_client.cpp
    src/core/ota_image.cpp
    src/core/device_profile.cpp
    src/devices/damiao/damiao_codec.cpp)
target_include_directories(canopy_core PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated")
target_include_directories(canopy_core PUBLIC include)
target_compile_definitions(canopy_core PUBLIC
    CANOPY_ENABLE_VIRTUAL_ADAPTERS=$<BOOL:${CANOPY_ENABLE_VIRTUAL_ADAPTERS}>
    CANOPY_HAS_VIRTUAL_BACKEND=$<BOOL:${CANOPY_HAS_VIRTUAL_BACKEND}>)
target_link_libraries(canopy_core
    PUBLIC canopy_wisp_protocol Wirelink::cpp_usb_ctrl Threads::Threads
    PRIVATE OnePID::OnePID wispcan::wispcan astrial::usb astrial::serial nlohmann_json::nlohmann_json)
if(CANOPY_HAS_VIRTUAL_BACKEND)
    if(IS_DIRECTORY "${CANOPY_WIRELINK_DIR}")
        set(ctrl_root "${CANOPY_WIRELINK_DIR}")
    else()
        set(ctrl_root "${CMAKE_CURRENT_SOURCE_DIR}/third_party/wirelink")
    endif()
    set(ctrl_src "${ctrl_root}/adapters/zephyr/usb_ctrl/src")
    add_library(canopy_wisp_ctrl_device STATIC "${ctrl_src}/protocol.c")
    target_include_directories(canopy_wisp_ctrl_device PUBLIC "${ctrl_src}")
    target_link_libraries(canopy_wisp_ctrl_device PUBLIC Wirelink::packet_port Wirelink::wire)
    canopy_target(canopy_wisp_ctrl_device)

    target_sources(canopy_core PRIVATE
        src/core/virtual_can_bus.cpp
        src/core/virtual_wisp_usb.cpp
        src/devices/dji_rm/dji_virtual.cpp
        src/devices/lingkong/lingkong_virtual.cpp
        src/devices/cubemars/cubemars_virtual.cpp
        src/devices/robstride/robstride_virtual.cpp
        src/devices/damiao/damiao_virtual.cpp)
    target_link_libraries(canopy_core PRIVATE canopy_wisp_ctrl_device)
endif()
canopy_target(canopy_core)
if(WIN32)
    target_link_libraries(canopy_core PRIVATE winmm)
endif()

if(CANOPY_BUILD_GUI)
    set(assets "${CMAKE_CURRENT_SOURCE_DIR}/assets")
    set(resources "${CMAKE_CURRENT_BINARY_DIR}/canopy-resources.c")
    add_custom_command(OUTPUT "${resources}"
        # Generate a portable byte array instead of a C string exceeding the C11 limit.
        COMMAND "${GLIB_COMPILE_RESOURCES}" --generate-source --compiler=msvc --c-name=canopy
            "--sourcedir=${assets}" "--target=${resources}" "--dependency-file=${resources}.d"
            "${assets}/resources.gresource.xml"
        DEPENDS "${assets}/resources.gresource.xml"
        DEPFILE "${resources}.d" VERBATIM)
    # Link GResource constructors into both app and test without archive extraction.
    add_library(canopy_ui OBJECT
        src/ui/main_window.cpp
        src/ui/adapter_popover.cpp
        src/ui/sparkline_widget.cpp
        src/ui/waveform_widget.cpp
        src/ui/bus_view.cpp
        src/ui/tx_pane.cpp
        src/ui/devices_view.cpp
        src/ui/modal_dialog.cpp
        src/ui/add_device_dialog.cpp
        src/ui/window_manager.cpp
        src/ui/device_detail_window.cpp
        src/ui/mode_segmented_bar.cpp
        src/devices/ui_registry.cpp
        src/devices/dji_rm/dji_card.cpp
        src/devices/dji_rm/dji_detail_panel.cpp
        src/devices/lingkong/lingkong_card.cpp
        src/devices/lingkong/lingkong_detail_panel.cpp
        src/devices/cubemars/cubemars_card.cpp
        src/devices/cubemars/cubemars_detail_panel.cpp
        src/devices/robstride/robstride_card.cpp
        src/devices/robstride/robstride_detail_panel.cpp
        src/devices/damiao/damiao_card.cpp
        src/devices/damiao/damiao_detail_panel.cpp
        src/ui/dual_track_slider.cpp
        src/ui/adapter_view.cpp
        src/ui/app_settings.cpp
        src/ui/theme.cpp
        "${resources}")
    target_link_libraries(canopy_ui PUBLIC canopy_core PkgConfig::GTKMM)
    target_compile_definitions(canopy_ui PRIVATE CANOPY_FIRMWARE_TREE="${CMAKE_CURRENT_SOURCE_DIR}/../wispcan")
    canopy_target(canopy_ui)

    add_executable(Canopy src/main.cpp)
    target_link_libraries(Canopy PRIVATE canopy_ui)
    canopy_target(Canopy)
    if(WIN32)
        target_sources(Canopy PRIVATE cmake/canopy.manifest cmake/canopy.rc)
        set_target_properties(Canopy PROPERTIES WIN32_EXECUTABLE TRUE)
        if(MSVC)
            target_link_options(Canopy PRIVATE /ENTRY:mainCRTStartup)
        endif()
        # libepoxy loads ANGLE dynamically at runtime, so applocal DLL scanning does not copy it.
        set(canopy_angle_dlls)
        foreach(angle_dll IN ITEMS libEGL.dll libGLESv2.dll)
            find_file(canopy_${angle_dll}_path "${angle_dll}"
                HINTS "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/bin"
                      "$ENV{VCPKG_ROOT}/installed/${VCPKG_TARGET_TRIPLET}/bin"
                NO_DEFAULT_PATH)
            if(canopy_${angle_dll}_path)
                list(APPEND canopy_angle_dlls "${canopy_${angle_dll}_path}")
            endif()
        endforeach()
        if(canopy_angle_dlls)
            add_custom_command(TARGET Canopy POST_BUILD
                COMMAND "${CMAKE_COMMAND}" -E copy_if_different
                        ${canopy_angle_dlls} "$<TARGET_FILE_DIR:Canopy>"
                VERBATIM)
            install(FILES ${canopy_angle_dlls} DESTINATION "${CMAKE_INSTALL_BINDIR}")
        endif()
    endif()
    if(APPLE)
        set(canopy_icns "${CMAKE_CURRENT_SOURCE_DIR}/assets/icons/canopy.icns")
        target_sources(Canopy PRIVATE "${canopy_icns}")
        set_source_files_properties("${canopy_icns}" PROPERTIES MACOSX_PACKAGE_LOCATION "Resources")
        set_target_properties(Canopy PROPERTIES
            MACOSX_BUNDLE TRUE
            MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_SOURCE_DIR}/cmake/Info.plist.in")
        if(TARGET wispcan)
            add_custom_command(TARGET Canopy POST_BUILD
                COMMAND "${CMAKE_COMMAND}" -E make_directory "$<TARGET_BUNDLE_CONTENT_DIR:Canopy>/Frameworks"
                COMMAND "${CMAKE_COMMAND}" -E copy_if_different
                        "$<TARGET_SONAME_FILE:wispcan>"
                        "$<TARGET_BUNDLE_CONTENT_DIR:Canopy>/Frameworks"
                VERBATIM)
            set_property(TARGET Canopy APPEND PROPERTY BUILD_RPATH "@executable_path/../Frameworks")
        endif()
    endif()
    include(GNUInstallDirs)
    if(APPLE)
        if(TARGET wispcan)
            install(TARGETS wispcan LIBRARY DESTINATION "Canopy.app/Contents/Frameworks")
            set_target_properties(Canopy PROPERTIES
                INSTALL_RPATH "@executable_path/../Frameworks;@loader_path/../${CMAKE_INSTALL_LIBDIR}")
        endif()
        install(TARGETS Canopy BUNDLE DESTINATION ".")
    else()
        if(TARGET wispcan AND NOT WIN32)
            install(TARGETS wispcan LIBRARY DESTINATION "${CMAKE_INSTALL_LIBDIR}")
            set_target_properties(Canopy PROPERTIES INSTALL_RPATH "$ORIGIN/../${CMAKE_INSTALL_LIBDIR}")
        elseif(TARGET wispcan AND WIN32)
            install(TARGETS wispcan RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")
        endif()
        install(TARGETS Canopy RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")
        if(UNIX AND NOT APPLE)
            install(FILES packaging/linux/org.wispcan.canopy.desktop
                DESTINATION "${CMAKE_INSTALL_DATADIR}/applications")
            install(FILES assets/icons/org.wispcan.canopy.svg
                DESTINATION "${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps")
            install(FILES packaging/linux/60-canopy.rules
                DESTINATION "${CMAKE_INSTALL_DATADIR}/canopy")
        endif()
    endif()
endif()

if(CANOPY_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()
