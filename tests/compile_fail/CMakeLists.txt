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
mthread_add_compile_fail_test(ignored_task MTHREAD_CF_IGNORED_TASK "(nodiscard|unused-result|C4834)")
mthread_add_compile_fail_test(copy_stop_hook MTHREAD_CF_COPY_STOP_HOOK "(deleted|error:|error C)")
mthread_add_compile_fail_test(copy_lock_guard MTHREAD_CF_COPY_LOCK_GUARD "(deleted|error:|error C)")
mthread_add_compile_fail_test(copy_limit_guard MTHREAD_CF_COPY_LIMIT_GUARD "(deleted|error:|error C)")
mthread_add_compile_fail_test(throwing_stop_callback MTHREAD_CF_THROWING_STOP_CALLBACK "(on_request|is_nothrow_invocable|error:|error C)")
mthread_add_compile_fail_test(unitless_sleep MTHREAD_CF_UNITLESS_SLEEP "(sleep|error:|error C)")
mthread_add_compile_fail_test(unitless_run_after MTHREAD_CF_UNITLESS_RUN_AFTER "(run_after|error:|error C)")
mthread_add_compile_fail_test(unitless_run_every MTHREAD_CF_UNITLESS_RUN_EVERY "(run_every|error:|error C)")
mthread_add_compile_fail_test(mixed_clock_run_at MTHREAD_CF_MIXED_CLOCK_RUN_AT "(run_at|time_point|error:|error C)")

if(MTHREAD_ENABLE_DIAG)
    mthread_add_compile_fail_test(bad_format MTHREAD_CF_BAD_FORMAT "(error:|error C)")
endif()

if(MTHREAD_NO_EXCEPTIONS)
    mthread_add_compile_fail_test(throw_in_noexcept MTHREAD_CF_THROW_IN_NOEXCEPT "(value_or_throw|error:|error C)")
endif()
