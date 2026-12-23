if(NOT DEFINED BUILD_TOOL OR NOT DEFINED BINARY_DIR OR NOT DEFINED TARGET_NAME)
    message(FATAL_ERROR "Missing required arguments for run_compile_fail.cmake")
endif()

set(_build_cmd "${BUILD_TOOL}" --build "${BINARY_DIR}" --target "${TARGET_NAME}")
if(DEFINED CONFIG AND NOT CONFIG STREQUAL "")
    list(APPEND _build_cmd --config "${CONFIG}")
endif()

execute_process(
    COMMAND ${_build_cmd}
    RESULT_VARIABLE _exit_code
    OUTPUT_VARIABLE _stdout
    ERROR_VARIABLE _stderr
)

set(_combined "${_stdout}\n${_stderr}")

if(_exit_code EQUAL 0)
    message(FATAL_ERROR
        "Compile-fail test '${TARGET_NAME}' unexpectedly SUCCEEDED!\nOutput:\n${_combined}"
    )
endif()

if(DEFINED EXPECTED_REGEX AND NOT EXPECTED_REGEX STREQUAL "")
    if(NOT _combined MATCHES "${EXPECTED_REGEX}")
        message(FATAL_ERROR
            "Compile-fail test '${TARGET_NAME}' failed as expected, but diagnostics did not match "
            "'${EXPECTED_REGEX}'.\nOutput:\n${_combined}"
        )
    endif()
endif()
