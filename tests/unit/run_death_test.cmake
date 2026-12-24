if(NOT DEFINED TEST_EXE OR NOT DEFINED CASE_NAME)
  message(FATAL_ERROR "Missing required arguments for run_death_test.cmake")
endif()

if(WIN32 AND DEFINED DLL_DIR AND NOT DLL_DIR STREQUAL "")
  set(ENV{PATH} "${DLL_DIR};$ENV{PATH}")
endif()

execute_process(
  COMMAND "${TEST_EXE}" "${CASE_NAME}"
  RESULT_VARIABLE _result
  OUTPUT_VARIABLE _stdout
  ERROR_VARIABLE _stderr
)

set(_combined "${_stdout}\n${_stderr}")

if("${_result}" STREQUAL "0")
  message(FATAL_ERROR
    "Death test '${CASE_NAME}' unexpectedly exited 0!\nOutput:\n${_combined}"
  )
endif()

if(DEFINED EXPECTED_REGEX AND NOT EXPECTED_REGEX STREQUAL "")
  if(NOT _combined MATCHES "${EXPECTED_REGEX}")
    message(FATAL_ERROR
      "Death test '${CASE_NAME}' terminated (${_result}), but output did not match "
      "'${EXPECTED_REGEX}'.\nOutput:\n${_combined}"
    )
  endif()
endif()
