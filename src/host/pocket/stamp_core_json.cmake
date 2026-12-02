include("${STAMP_SCRIPT}")
set(_ver "${_stamp_bare}")
string(LENGTH "${_ver}" _len)
if(_len GREATER 31)
    message(FATAL_ERROR "metadata.version over 31 chars: '${_ver}'")
endif()
string(TIMESTAMP _date "%Y-%m-%d" UTC)
file(READ "${CORE_JSON}" _json)
foreach(_key version date_release)
    string(REGEX MATCHALL "\"${_key}\"[ \t]*:" _m "${_json}")
    list(LENGTH _m _n)
    if(NOT _n EQUAL 1)
        message(FATAL_ERROR "${CORE_JSON}: expected one \"${_key}\", found ${_n}")
    endif()
endforeach()
string(REGEX REPLACE "(\"version\"[ \t]*:[ \t]*)\"[^\"]*\"" "\\1\"${_ver}\""
    _json "${_json}")
string(REGEX REPLACE "(\"date_release\"[ \t]*:[ \t]*)\"[^\"]*\"" "\\1\"${_date}\""
    _json "${_json}")
file(WRITE "${CORE_JSON}" "${_json}")

# credits.txt goes beside core.json, where the Pocket's info.txt points to
# it. The fit depends on CMakeLists.txt, so the package step copies it here
# rather than there. machine.cmake makes it a configure dependency, and every
# configure rewrites the stamp script this package step depends on, so an
# edit reaches the package.
get_filename_component(_core_dir "${CORE_JSON}" DIRECTORY)
file(COPY "${CMAKE_CURRENT_LIST_DIR}/credits.txt" DESTINATION "${_core_dir}")
