if(NOT DEFINED SOURCE_DIR OR NOT DEFINED BINARY_DIR)
    message(FATAL_ERROR "UpdateCompileCommands.cmake requires -DSOURCE_DIR and -DBINARY_DIR.")
endif()

set(_src_cc "${BINARY_DIR}/compile_commands.json")
if(NOT EXISTS "${_src_cc}")
    return()
endif()

set(_build_root "${SOURCE_DIR}/build")
file(MAKE_DIRECTORY "${_build_root}")

file(REAL_PATH "${_build_root}" _build_root_real)
file(REAL_PATH "${BINARY_DIR}" _binary_dir_real)

# If configured directly in build/ (e.g. `cmake -B build`), build/compile_commands.json
# is already the generated database itself; never overwrite it with a self-symlink.
if(_binary_dir_real STREQUAL _build_root_real)
    return()
endif()

set(_src_cc_real "${_binary_dir_real}/compile_commands.json")
if(NOT EXISTS "${_src_cc_real}")
    return()
endif()

cmake_path(IS_PREFIX _build_root_real "${_binary_dir_real}" NORMALIZE _is_under_build_root)
if(_is_under_build_root)
    file(RELATIVE_PATH _link_target "${_build_root_real}" "${_src_cc_real}")
else()
    set(_link_target "${_src_cc_real}")
endif()

set(_dst_link "${_build_root}/compile_commands.json")
if(IS_SYMLINK "${_dst_link}")
    file(READ_SYMLINK "${_dst_link}" _current_target)
    cmake_path(SET _current_norm NORMALIZE "${_current_target}")
    cmake_path(COMPARE "${_current_norm}" EQUAL "${_link_target}" _same_target)
    if(_same_target)
        return()
    endif()
endif()

if(IS_DIRECTORY "${_dst_link}" AND NOT IS_SYMLINK "${_dst_link}")
    message(FATAL_ERROR
        "Cannot create '${_dst_link}' symlink because a directory exists at that path."
    )
endif()

string(MD5 _dir_hash "${BINARY_DIR}")
set(_tmp_link "${_build_root}/.compile_commands.json.${_dir_hash}.tmp")
file(REMOVE "${_tmp_link}")

file(CREATE_LINK "${_link_target}" "${_tmp_link}" RESULT _link_result SYMBOLIC)
if(_link_result STREQUAL "0")
    file(RENAME "${_tmp_link}" "${_dst_link}" RESULT _rename_result)
    if(NOT _rename_result STREQUAL "0")
        file(REMOVE "${_tmp_link}")
        message(WARNING
            "Failed to replace '${_dst_link}' with symlink to '${_link_target}': ${_rename_result}"
        )
    endif()
    return()
endif()

file(REMOVE "${_tmp_link}")
if(WIN32)
    # Unprivileged Windows accounts without Developer Mode cannot create symlinks;
    # fall back to copying so editors still receive the active compile database.
    file(COPY_FILE "${_src_cc_real}" "${_tmp_link}" RESULT _copy_result)
    if(_copy_result STREQUAL "0")
        file(RENAME "${_tmp_link}" "${_dst_link}" RESULT _rename_result)
        if(NOT _rename_result STREQUAL "0")
            file(REMOVE "${_tmp_link}")
            message(WARNING "Failed to update '${_dst_link}': ${_rename_result}")
        endif()
    else()
        file(REMOVE "${_tmp_link}")
        message(WARNING
            "Failed to symlink or copy '${_src_cc_real}' to '${_dst_link}': "
            "symlink=(${_link_result}), copy=(${_copy_result})"
        )
    endif()
else()
    message(FATAL_ERROR
        "Failed to create symlink '${_dst_link}' -> '${_link_target}': ${_link_result}"
    )
endif()
