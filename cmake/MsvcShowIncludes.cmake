# Ninja tracks MSVC header dependencies by matching the localized
# "/showIncludes" prefix. With a non-English Visual Studio, CMake detects that
# prefix without /utf-8 and stores it in the wrong encoding, while our targets
# build with /utf-8. Ninja then records no header dependencies, and changing a
# header leaves stale objects (for example a class layout mismatch that crashes
# at startup). Detect the prefix again with /utf-8 and decode it as UTF-8.
if(NOT (MSVC AND CMAKE_GENERATOR MATCHES "Ninja") OR CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
    return()
endif()

set(_probe_dir "${CMAKE_BINARY_DIR}/CMakeFiles/showincludes-probe")
file(MAKE_DIRECTORY "${_probe_dir}")
file(WRITE "${_probe_dir}/probe.h" "")
file(WRITE "${_probe_dir}/probe.c" "#include \"probe.h\"\n")
execute_process(
    COMMAND "${CMAKE_C_COMPILER}" /nologo /utf-8 /showIncludes /Zs probe.c
    WORKING_DIRECTORY "${_probe_dir}"
    OUTPUT_VARIABLE _probe_out ERROR_VARIABLE _probe_err
    ENCODING UTF-8)
string(APPEND _probe_out "\n${_probe_err}")
if(_probe_out MATCHES "\n([^\n]*[^ \n])[ ]+[^\n]*probe\\.h")
    # Keep the trailing spaces exactly as cl prints them before the path.
    string(REGEX MATCH "\n[^\n]*probe\\.h" _line "\n${_probe_out}")
    string(REGEX REPLACE "^\n" "" _line "${_line}")
    string(REGEX REPLACE "[A-Za-z]:\\\\.*$|\\\\\\\\.*$|/.*$" "" _prefix "${_line}")
    if(_prefix AND NOT _prefix STREQUAL CMAKE_CL_SHOWINCLUDES_PREFIX)
        message(STATUS "MSVC /showIncludes prefix (UTF-8): \"${_prefix}\"")
        foreach(_var IN ITEMS CMAKE_CL_SHOWINCLUDES_PREFIX CMAKE_C_CL_SHOWINCLUDES_PREFIX
                              CMAKE_CXX_CL_SHOWINCLUDES_PREFIX)
            set(${_var} "${_prefix}")
        endforeach()
    endif()
else()
    message(WARNING "Could not detect the MSVC /showIncludes prefix; header changes may not trigger rebuilds")
endif()
unset(_probe_dir)
unset(_probe_out)
unset(_probe_err)
unset(_line)
unset(_prefix)
