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
mthread_add_compile_fail_test(ignored_pool_stop MTHREAD_CF_IGNORED_POOL_STOP "(nodiscard|unused-result|C4834)")
mthread_add_compile_fail_test(copy_stop_hook MTHREAD_CF_COPY_STOP_HOOK "(deleted|error:|error C)")
mthread_add_compile_fail_test(copy_lock_guard MTHREAD_CF_COPY_LOCK_GUARD "(deleted|error:|error C)")
mthread_add_compile_fail_test(copy_limit_guard MTHREAD_CF_COPY_LIMIT_GUARD "(deleted|error:|error C)")
mthread_add_compile_fail_test(throwing_stop_callback MTHREAD_CF_THROWING_STOP_CALLBACK "(on_request|is_nothrow_invocable|error:|error C)")
mthread_add_compile_fail_test(throwing_weak_stop_callback MTHREAD_CF_THROWING_WEAK_STOP_CALLBACK "(on_request_weak|is_nothrow_invocable|error:|error C)")
mthread_add_compile_fail_test(unitless_sleep MTHREAD_CF_UNITLESS_SLEEP "(sleep|error:|error C)")
mthread_add_compile_fail_test(unitless_get_in MTHREAD_CF_UNITLESS_GET_IN "(get_in|error:|error C)")
mthread_add_compile_fail_test(unitless_put_in MTHREAD_CF_UNITLESS_PUT_IN "(put_in|error:|error C)")
mthread_add_compile_fail_test(old_put_in_order MTHREAD_CF_OLD_PUT_IN_ORDER "(put_in|error:|error C)")
mthread_add_compile_fail_test(unitless_run_after MTHREAD_CF_UNITLESS_RUN_AFTER "(run_after|error:|error C)")
mthread_add_compile_fail_test(unitless_run_every MTHREAD_CF_UNITLESS_RUN_EVERY "(run_every|error:|error C)")
mthread_add_compile_fail_test(mixed_clock_run_at MTHREAD_CF_MIXED_CLOCK_RUN_AT "(run_at|time_point|error:|error C)")
mthread_add_compile_fail_test(ref_return_guarded_with MTHREAD_CF_REF_RETURN_GUARDED_WITH "(reference|static_assert|error:|error C)")
mthread_add_compile_fail_test(ref_return_spawn MTHREAD_CF_REF_RETURN_SPAWN "(reference|static_assert|error:|error C)")
mthread_add_compile_fail_test(post_non_void MTHREAD_CF_POST_NON_VOID "(void|static_assert|error:|error C)")
mthread_add_compile_fail_test(copy_lock MTHREAD_CF_COPY_LOCK "(deleted|error:|error C)")
mthread_add_compile_fail_test(copy_limit MTHREAD_CF_COPY_LIMIT "(deleted|error:|error C)")
mthread_add_compile_fail_test(copy_queue MTHREAD_CF_COPY_QUEUE "(deleted|error:|error C)")
mthread_add_compile_fail_test(copy_event MTHREAD_CF_COPY_EVENT "(deleted|error:|error C)")
mthread_add_compile_fail_test(copy_guarded MTHREAD_CF_COPY_GUARDED "(deleted|error:|error C)")
mthread_add_compile_fail_test(copy_worker_pool MTHREAD_CF_COPY_WORKER_POOL "(deleted|error:|error C)")
mthread_add_compile_fail_test(copy_task MTHREAD_CF_COPY_TASK "(deleted|error:|error C)")
mthread_add_compile_fail_test(copy_rw_lock MTHREAD_CF_COPY_RW_LOCK "(deleted|error:|error C)")
mthread_add_compile_fail_test(copy_read_guard MTHREAD_CF_COPY_READ_GUARD "(deleted|error:|error C)")
mthread_add_compile_fail_test(copy_write_guard MTHREAD_CF_COPY_WRITE_GUARD "(deleted|error:|error C)")
mthread_add_compile_fail_test(copy_latch MTHREAD_CF_COPY_LATCH "(deleted|error:|error C)")
mthread_add_compile_fail_test(copy_barrier MTHREAD_CF_COPY_BARRIER "(deleted|error:|error C)")
mthread_add_compile_fail_test(copy_sharded_counter MTHREAD_CF_COPY_SHARDED_COUNTER "(deleted|error:|error C)")
mthread_add_compile_fail_test(copy_spsc_sender MTHREAD_CF_COPY_SPSC_SENDER "(deleted|error:|error C)")
mthread_add_compile_fail_test(copy_spsc_receiver MTHREAD_CF_COPY_SPSC_RECEIVER "(deleted|error:|error C)")
mthread_add_compile_fail_test(copy_oneshot_sender MTHREAD_CF_COPY_ONESHOT_SENDER "(deleted|error:|error C)")
mthread_add_compile_fail_test(copy_oneshot_receiver MTHREAD_CF_COPY_ONESHOT_RECEIVER "(deleted|error:|error C)")
mthread_add_compile_fail_test(copy_watch_sender MTHREAD_CF_COPY_WATCH_SENDER "(deleted|error:|error C)")
mthread_add_compile_fail_test(copy_watch_receiver MTHREAD_CF_COPY_WATCH_RECEIVER "(deleted|error:|error C)")
mthread_add_compile_fail_test(ignored_spsc_try_put MTHREAD_CF_IGNORED_SPSC_TRY_PUT "(nodiscard|unused-result|C4834)")
mthread_add_compile_fail_test(ignored_oneshot_try_get MTHREAD_CF_IGNORED_ONESHOT_TRY_GET "(nodiscard|unused-result|C4834)")

mthread_add_compile_fail_test(bad_format MTHREAD_CF_BAD_FORMAT "(error:|error C)")

if(MTHREAD_ENABLE_SIM)
    mthread_add_compile_fail_test(copy_sim_scheduler MTHREAD_CF_COPY_SIM_SCHEDULER "(deleted|error:|error C)")
    mthread_add_compile_fail_test(copy_sim_task MTHREAD_CF_COPY_SIM_TASK "(deleted|error:|error C)")
    mthread_add_compile_fail_test(ref_return_sim_run MTHREAD_CF_REF_RETURN_SIM_RUN "(reference|static_assert|error:|error C)")
    if(MTHREAD_ENABLE_MANAGER)
        mthread_add_compile_fail_test(copy_sim_manager MTHREAD_CF_COPY_SIM_MANAGER "(deleted|error:|error C)")
        mthread_add_compile_fail_test(ignored_sim_manager_shutdown_in MTHREAD_CF_IGNORED_SIM_MANAGER_SHUTDOWN_IN "(nodiscard|unused-result|C4834)")
    endif()
endif()

if(MTHREAD_ENABLE_MANAGER)
    mthread_add_compile_fail_test(copy_manager MTHREAD_CF_COPY_MANAGER "(deleted|error:|error C)")
    mthread_add_compile_fail_test(ignored_manager_close MTHREAD_CF_IGNORED_MANAGER_CLOSE "(nodiscard|unused-result|C4834)")
    mthread_add_compile_fail_test(ignored_manager_stop MTHREAD_CF_IGNORED_MANAGER_STOP "(nodiscard|unused-result|C4834)")
    mthread_add_compile_fail_test(ignored_manager_shutdown_in MTHREAD_CF_IGNORED_MANAGER_SHUTDOWN_IN "(nodiscard|unused-result|C4834)")
    mthread_add_compile_fail_test(manager_private_fn MTHREAD_CF_MANAGER_PRIVATE_FN "(fn|unique_fn|error:|error C)")
    mthread_add_compile_fail_test(manager_private_os MTHREAD_CF_MANAGER_PRIVATE_OS "(os|os_thread|error:|error C)")
    mthread_add_compile_fail_test(manager_private_exec_internal MTHREAD_CF_MANAGER_PRIVATE_EXEC_INTERNAL "(enqueue_ready|error:|error C)")
endif()

if(MTHREAD_ENABLE_MEMORY)
    mthread_add_compile_fail_test(copy_slab_allocator MTHREAD_CF_COPY_SLAB_ALLOCATOR "(deleted|error:|error C)")
    mthread_add_compile_fail_test(copy_ebr_domain MTHREAD_CF_COPY_EBR_DOMAIN "(deleted|error:|error C)")
    mthread_add_compile_fail_test(copy_ebr_guard MTHREAD_CF_COPY_EBR_GUARD "(deleted|error:|error C)")
    mthread_add_compile_fail_test(copy_hazard_domain MTHREAD_CF_COPY_HAZARD_DOMAIN "(deleted|error:|error C)")
    mthread_add_compile_fail_test(copy_hazard_guard MTHREAD_CF_COPY_HAZARD_GUARD "(deleted|error:|error C)")
endif()

if(MTHREAD_ENABLE_DIAG)
    mthread_add_compile_fail_test(bad_format_diag MTHREAD_CF_BAD_FORMAT_DIAG "(error:|error C)")
endif()

if(MTHREAD_NO_EXCEPTIONS)
    mthread_add_compile_fail_test(throw_in_noexcept MTHREAD_CF_THROW_IN_NOEXCEPT "(value_or_throw|error:|error C)")
endif()

mthread_add_compile_fail_test(hidden_fn MTHREAD_CF_HIDDEN_FN "(fn|unique_fn|error:|error C)")
mthread_add_compile_fail_test(hidden_time MTHREAD_CF_HIDDEN_TIME "(time|saturating_duration|error:|error C)")
mthread_add_compile_fail_test(hidden_wait MTHREAD_CF_HIDDEN_WAIT "(wait|make_wakeup_hook|error:|error C)")
mthread_add_compile_fail_test(hidden_os MTHREAD_CF_HIDDEN_OS "(os|os_thread|error:|error C)")
mthread_add_compile_fail_test(hidden_sync_release MTHREAD_CF_HIDDEN_SYNC_RELEASE "(release_lock_state|error:|error C)")
mthread_add_compile_fail_test(hidden_exec_enqueue MTHREAD_CF_HIDDEN_EXEC_ENQUEUE "(enqueue_ready|error:|error C)")
