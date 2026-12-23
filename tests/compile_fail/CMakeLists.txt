function(mthread_add_compile_fail_test name macro expected_regex)
    set(_target "mthread_cf_${name}")
    add_executable("${_target}" EXCLUDE_FROM_ALL compile_fail_cases.cpp)
    target_link_libraries("${_target}" PRIVATE mthread::mthread)
    target_compile_features("${_target}" PRIVATE cxx_std_23)
    set_target_properties("${_target}" PROPERTIES
        CXX_EXTENSIONS OFF
        CXX_SCAN_FOR_MODULES ON
    )
    target_compile_definitions("${_target}" PRIVATE "${macro}=1")
    if(MTHREAD_NO_EXCEPTIONS)
        if(MSVC)
            target_compile_options("${_target}" PRIVATE /EHs-c- /GR-)
            target_compile_definitions("${_target}" PRIVATE _HAS_EXCEPTIONS=0)
        else()
            target_compile_options("${_target}" PRIVATE -fno-exceptions -fno-rtti)
        endif()
    endif()
    if(MSVC)
        target_compile_options("${_target}" PRIVATE /W4 /WX /permissive-)
    else()
        target_compile_options("${_target}" PRIVATE
            -Wall -Wextra -Wpedantic -Wconversion -Wsign-conversion -Wshadow -Werror
        )
    endif()

    add_test(
        NAME "mthread.compile_fail.${name}"
        COMMAND "${CMAKE_COMMAND}"
            "-DBUILD_TOOL=${CMAKE_COMMAND}"
            "-DBINARY_DIR=${CMAKE_BINARY_DIR}"
            "-DTARGET_NAME=${_target}"
            "-DEXPECTED_REGEX=${expected_regex}"
            "$<$<BOOL:${CMAKE_CONFIGURATION_TYPES}>:-DCONFIG=$<CONFIG>>"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/run_compile_fail.cmake"
    )
    set_tests_properties("mthread.compile_fail.${name}" PROPERTIES
        RESOURCE_LOCK mthread_compile_fail_build
    )
endfunction()

mthread_add_compile_fail_test(ignored_result MTHREAD_CF_IGNORED_RESULT "(nodiscard|unused-result|C4834)")
mthread_add_compile_fail_test(ignored_error MTHREAD_CF_IGNORED_ERROR "(nodiscard|unused|C4834)")
mthread_add_compile_fail_test(bare_int_error MTHREAD_CF_BARE_INT_ERROR "(error:|error C)")
mthread_add_compile_fail_test(swapped_trace_span MTHREAD_CF_SWAPPED_TRACE_SPAN "(error:|error C)")
mthread_add_compile_fail_test(unitless_timeout MTHREAD_CF_UNITLESS_TIMEOUT "(deadline_after|error:|error C)")
mthread_add_compile_fail_test(swapped_timeout_deadline MTHREAD_CF_SWAPPED_TIMEOUT_DEADLINE "(error:|error C)")
mthread_add_compile_fail_test(mixed_clock_domain MTHREAD_CF_MIXED_CLOCK_DOMAIN "(error:|error C)")
mthread_add_compile_fail_test(copy_stop_source MTHREAD_CF_COPY_STOP_SOURCE "(deleted|error:|error C)")
mthread_add_compile_fail_test(ignored_context MTHREAD_CF_IGNORED_CONTEXT "(nodiscard|unused-result|C4834)")
mthread_add_compile_fail_test(unnamed_shield MTHREAD_CF_UNNAMED_SHIELD "(nodiscard|unused|C4834)")
mthread_add_compile_fail_test(concept_op_state MTHREAD_CF_CONCEPT_OP_STATE "(static_assert|static assertion|operation_state)")
mthread_add_compile_fail_test(concept_receiver MTHREAD_CF_CONCEPT_RECEIVER "(static_assert|static assertion|receiver)")
mthread_add_compile_fail_test(concept_sender MTHREAD_CF_CONCEPT_SENDER "(static_assert|static assertion|sender)")
mthread_add_compile_fail_test(concept_scheduler MTHREAD_CF_CONCEPT_SCHEDULER "(static_assert|static assertion|scheduler)")
mthread_add_compile_fail_test(concept_stop_token MTHREAD_CF_CONCEPT_STOP_TOKEN "(static_assert|static assertion|stop_token_like)")
mthread_add_compile_fail_test(concept_awaitable MTHREAD_CF_CONCEPT_AWAITABLE "(static_assert|static assertion|awaitable)")
mthread_add_compile_fail_test(concept_async_stream MTHREAD_CF_CONCEPT_ASYNC_STREAM "(static_assert|static assertion|async_stream)")

if(MTHREAD_ENABLE_DIAG)
    mthread_add_compile_fail_test(bad_format MTHREAD_CF_BAD_FORMAT "(error:|error C)")
endif()

if(MTHREAD_NO_EXCEPTIONS)
    mthread_add_compile_fail_test(throw_in_noexcept MTHREAD_CF_THROW_IN_NOEXCEPT "(value_or_throw|error:|error C)")
endif()
