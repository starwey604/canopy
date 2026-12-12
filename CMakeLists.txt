cmake_minimum_required(VERSION 3.22)
include(cmake/CheckToolchain.cmake)
project(Canopy VERSION 0.1.0 LANGUAGES C CXX)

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
set(CANOPY_ASTRIAL_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../astrial" CACHE PATH "Astrial source checkout")
set(CANOPY_WIRELINK_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../wirelink" CACHE PATH "Wirelink source checkout")
set(CANOPY_WISP_EXT_SCHEMA "${CMAKE_CURRENT_SOURCE_DIR}/protocols/wisp_ext.wl" CACHE FILEPATH "WispCAN schema")

include(cmake/FindDependencies.cmake)
if(NOT WIRELINK_WLC_EXECUTABLE)
    find_program(canopy_wlc wlc HINTS
        "${CMAKE_CURRENT_SOURCE_DIR}/../wlc/target/release"
        "${CMAKE_CURRENT_SOURCE_DIR}/../wlc/target/debug"
        NO_CMAKE_FIND_ROOT_PATH NO_CACHE REQUIRED)
    set(WIRELINK_WLC_EXECUTABLE "${canopy_wlc}" CACHE FILEPATH "Host WLC compiler" FORCE)
endif()

if(IS_DIRECTORY "${CANOPY_ASTRIAL_DIR}")
    set(ASTRIAL_ENABLE_USB ON CACHE STRING "Build Astrial USB" FORCE)
    foreach(feature IN ITEMS BUILD_TESTS BUILD_EXAMPLES BUILD_HIL INSTALL ENABLE_IPO)
        set(ASTRIAL_${feature} OFF CACHE BOOL "Unused by Canopy" FORCE)
    endforeach()
    add_subdirectory("${CANOPY_ASTRIAL_DIR}" astrial EXCLUDE_FROM_ALL)
else()
    find_package(astrial 0.2 CONFIG REQUIRED COMPONENTS usb)
endif()

if(IS_DIRECTORY "${CANOPY_WIRELINK_DIR}")
    foreach(feature IN ITEMS INSTALL BUILD_EXAMPLES BUILD_UDP_ADAPTER BUILD_ASTRIAL_ADAPTER
            BUILD_ASTRIAL_USB_ADAPTER BUILD_SPI_ADAPTER BUILD_BENCHMARKS BUILD_FUZZERS BUILD_PACKET_TOOLS)
        set(WIRELINK_${feature} OFF CACHE BOOL "Unused by Canopy" FORCE)
    endforeach()
    # cpp_host selects its own runtime and internal UDP dependency.
    set(WIRELINK_BUILD_USB_CTRL_ADAPTER ON CACHE BOOL "EP0 transport" FORCE)
    set(WIRELINK_BUILD_CPP_BINDINGS ON CACHE BOOL "Host sessions" FORCE)
    add_subdirectory("${CANOPY_WIRELINK_DIR}" wirelink EXCLUDE_FROM_ALL)
    set(ctrl_root "${CANOPY_WIRELINK_DIR}")
else()
    find_package(Wirelink 1.0 CONFIG REQUIRED COMPONENTS cpp_usb_ctrl)
    # The installed SDK omits the device-side C implementation and private headers.
    set(ctrl_root "${CMAKE_CURRENT_SOURCE_DIR}/third_party/wirelink")
endif()

wirelink_wlc_generate(TARGET canopy_wisp_protocol SCHEMA "${CANOPY_WISP_EXT_SCHEMA}" ALL_NODES)
# Keep static handler definitions in the same archive as their callers. A codec-only
# consumer must also resolve every device hook on single-pass static linkers.
target_sources(canopy_wisp_protocol PRIVATE src/core/wisp_device_hooks.cpp)
target_include_directories(canopy_wisp_protocol PUBLIC include)
canopy_target(canopy_wisp_protocol)

set(ctrl_src "${ctrl_root}/adapters/zephyr/usb_ctrl/src")
add_library(canopy_wisp_ctrl_device STATIC "${ctrl_src}/protocol.c")
target_include_directories(canopy_wisp_ctrl_device PUBLIC "${ctrl_src}")
target_link_libraries(canopy_wisp_ctrl_device PUBLIC Wirelink::packet_port Wirelink::wire)
canopy_target(canopy_wisp_ctrl_device)

set(profile "${CMAKE_CURRENT_SOURCE_DIR}/assets/profiles/damiao_dm4310.json")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${profile}")
file(READ "${profile}" DM4310_JSON)
configure_file(cmake/dm4310.h.in generated/dm4310.h @ONLY)
add_library(canopy_core STATIC
    src/core/version.cpp
    src/core/session.cpp
    src/core/astrial_usb_transport.cpp
    src/core/socketcan_backend.cpp
    src/core/virtual_can_bus.cpp
    src/core/virtual_wisp_usb.cpp
    src/core/gs_usb_client.cpp
    src/core/wisp_ext_client.cpp
    src/core/ota_image.cpp
    src/core/device_profile.cpp
    src/core/damiao_codec.cpp)
target_include_directories(canopy_core PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated")
target_include_directories(canopy_core PUBLIC include)
target_link_libraries(canopy_core
    PUBLIC canopy_wisp_protocol Wirelink::cpp_usb_ctrl Threads::Threads
    PRIVATE canopy_wisp_ctrl_device astrial::usb nlohmann_json::nlohmann_json)
canopy_target(canopy_core)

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
        src/ui/bus_view.cpp
        src/ui/tx_pane.cpp
        src/ui/devices_view.cpp
        src/ui/dual_track_slider.cpp
        src/ui/diagnostics_panel.cpp
        "${resources}")
    target_link_libraries(canopy_ui PUBLIC canopy_core PkgConfig::GTKMM)
    canopy_target(canopy_ui)

    add_executable(Canopy src/main.cpp)
    target_link_libraries(Canopy PRIVATE canopy_ui)
    canopy_target(Canopy)
    if(WIN32)
        set_target_properties(Canopy PROPERTIES WIN32_EXECUTABLE TRUE)
        if(MSVC)
            target_link_options(Canopy PRIVATE /ENTRY:mainCRTStartup)
        endif()
    endif()
    include(GNUInstallDirs)
    install(TARGETS Canopy RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")
endif()

if(CANOPY_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()
