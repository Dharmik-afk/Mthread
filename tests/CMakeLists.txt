find_package(mtest CONFIG QUIET)

if(NOT mtest_FOUND)
    include(FetchContent)
    set(FETCHCONTENT_UPDATES_DISCONNECTED ON)
    set(MTEST_BUILD_TESTS OFF CACHE BOOL "" FORCE)
    set(MTEST_INSTALL OFF CACHE BOOL "" FORCE)
    FetchContent_Declare(
        mtest
        GIT_REPOSITORY https://github.com/Dharmik-afk/Mtest.git
        GIT_TAG afd971dbb1d76555fce69b404b3416c6600fa098f3118f044eb482fe630afd84
    )
    FetchContent_MakeAvailable(mtest)
    list(APPEND CMAKE_MODULE_PATH "${mtest_SOURCE_DIR}/cmake")
    if(TARGET mtest)
        mthread_apply_sanitizers(mtest)
    endif()
    if(TARGET mtest_main)
        mthread_apply_sanitizers(mtest_main)
    endif()
endif()

include(MtestHelpers)

set(_mtest_props)
if(MTHREAD_TEST_ENV)
    list(APPEND _mtest_props PROPERTIES ENVIRONMENT "${MTHREAD_TEST_ENV}")
endif()

function(mthread_configure_mtest_target target_name source_file)
    mtest_add_test("${target_name}"
        SOURCES
            "${source_file}"
        LIBS
            mthread::mthread
        ${_mtest_props}
    )
    # Keep -Werror off for test targets that import external mtest modules (CMake BMI synthesis).
    mthread_apply_warnings("${target_name}" NO_WERROR)
    mthread_apply_sanitizers("${target_name}")
    target_compile_definitions("${target_name}" PRIVATE
        "MTHREAD_ENABLE_DIAG=$<BOOL:${MTHREAD_ENABLE_DIAG}>"
        "MTHREAD_ENABLE_MEMORY=$<BOOL:${MTHREAD_ENABLE_MEMORY}>"
        "MTHREAD_ENABLE_CORO=$<BOOL:${MTHREAD_ENABLE_CORO}>"
        "MTHREAD_ENABLE_SIM=$<BOOL:${MTHREAD_ENABLE_SIM}>"
        "MTHREAD_ENABLE_MANAGER=$<BOOL:${MTHREAD_ENABLE_MANAGER}>"
    )
endfunction()

mthread_configure_mtest_target(mthread_test_bootstrap unit/test_bootstrap.cpp)
mthread_configure_mtest_target(mthread_test_layout unit/test_layout.cpp)
target_link_libraries(mthread_test_layout PRIVATE mthread::fn)
mthread_configure_mtest_target(mthread_test_core unit/test_core.cpp)
target_link_libraries(mthread_test_core PRIVATE mthread::fn)
mthread_configure_mtest_target(mthread_test_sync unit/test_sync.cpp)
mthread_configure_mtest_target(mthread_test_exec unit/test_exec.cpp)
target_link_libraries(mthread_test_exec PRIVATE mthread::os)
mthread_configure_mtest_target(mthread_test_memory unit/test_memory.cpp)
mthread_configure_mtest_target(mthread_test_coro unit/test_coro.cpp)
mthread_configure_mtest_target(mthread_test_sim unit/test_sim.cpp)
mthread_configure_mtest_target(mthread_test_sim_manager_parity unit/test_sim_manager_parity.cpp)
mthread_configure_mtest_target(mthread_test_manager unit/test_manager.cpp)
target_link_libraries(mthread_test_manager PRIVATE mthread::os)
mthread_configure_mtest_target(mthread_test_manager_parity unit/test_manager_parity.cpp)
mthread_configure_mtest_target(mthread_test_manager_shared_scenarios unit/test_manager_shared_scenarios.cpp)

add_executable(mthread_test_coro_alloc unit/test_coro_alloc.cpp)
target_link_libraries(mthread_test_coro_alloc PRIVATE mthread::mthread)
target_compile_definitions(mthread_test_coro_alloc PRIVATE
    "MTHREAD_ENABLE_CORO=$<BOOL:${MTHREAD_ENABLE_CORO}>"
)
mthread_apply_feature_options(mthread_test_coro_alloc)
mthread_apply_warnings(mthread_test_coro_alloc)
mthread_apply_sanitizers(mthread_test_coro_alloc)
add_test(NAME mthread.coro.alloc COMMAND mthread_test_coro_alloc)
if(MTHREAD_TEST_ENV)
    set_tests_properties(mthread.coro.alloc PROPERTIES ENVIRONMENT "${MTHREAD_TEST_ENV}")
endif()

add_executable(mthread_test_update_example unit/test_update_example.cpp)
target_link_libraries(mthread_test_update_example PRIVATE mthread::mthread)
mthread_apply_feature_options(mthread_test_update_example)
mthread_apply_warnings(mthread_test_update_example)
mthread_apply_sanitizers(mthread_test_update_example)
add_test(NAME mthread.update_example COMMAND mthread_test_update_example)
if(MTHREAD_TEST_ENV)
    set_tests_properties(mthread.update_example PROPERTIES ENVIRONMENT "${MTHREAD_TEST_ENV}")
endif()

add_executable(mthread_test_death unit/test_death.cpp)
target_link_libraries(mthread_test_death PRIVATE mthread::mthread)
target_compile_definitions(mthread_test_death PRIVATE
    "MTHREAD_ENABLE_MEMORY=$<BOOL:${MTHREAD_ENABLE_MEMORY}>"
    "MTHREAD_ENABLE_CORO=$<BOOL:${MTHREAD_ENABLE_CORO}>"
    "MTHREAD_ENABLE_SIM=$<BOOL:${MTHREAD_ENABLE_SIM}>"
    "MTHREAD_ENABLE_MANAGER=$<BOOL:${MTHREAD_ENABLE_MANAGER}>"
)
mthread_apply_feature_options(mthread_test_death)
mthread_apply_warnings(mthread_test_death)
mthread_apply_sanitizers(mthread_test_death)

set(_death_cases
    lock_hold_reentry
    guarded_with_reentry
    limit_zero
    queue_zero
    moved_from_lock
    moved_from_pool
    moved_from_task
    rw_lock_read_reentry
    rw_lock_write_reentry
    rw_lock_read_to_write_reentry
    rw_lock_write_to_read_reentry
    latch_negative
    latch_over_countdown
    barrier_zero
    barrier_drop_past_zero
    moved_from_rw_lock
    moved_from_sharded_counter
    fail_errc_ok
    fail_error_ok
    moved_from_spsc_sender
    moved_from_oneshot_receiver
    moved_from_watch_sender
)
if(MTHREAD_ENABLE_MEMORY)
    list(APPEND _death_cases
        moved_from_slab_allocator
        moved_from_ebr_domain
        moved_from_hazard_domain
    )
endif()
if(MTHREAD_ENABLE_SIM)
    list(APPEND _death_cases
        moved_from_sim_scheduler
        moved_from_sim_task
    )
    if(MTHREAD_ENABLE_MANAGER)
        list(APPEND _death_cases moved_from_sim_manager)
    endif()
endif()
if(MTHREAD_ENABLE_CORO)
    list(APPEND _death_cases
        moved_from_async_scope
        moved_from_stream
        moved_from_async_lock
        moved_from_async_limit
        moved_from_async_event
        moved_from_strand
        async_limit_zero
        stream_zero
    )
endif()
if(MTHREAD_ENABLE_MANAGER)
    list(APPEND _death_cases manager_blocking_when_absent)
endif()

foreach(_death_case IN LISTS _death_cases)
    add_test(
        NAME "mthread.death.${_death_case}"
        COMMAND "${CMAKE_COMMAND}"
            "-DTEST_EXE=$<TARGET_FILE:mthread_test_death>"
            "-DDLL_DIR=$<TARGET_FILE_DIR:mthread>"
            "-DCASE_NAME=${_death_case}"
            "-DEXPECTED_REGEX=Mthread assertion failed:"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/unit/run_death_test.cmake"
    )
    if(MTHREAD_TEST_ENV)
        set_tests_properties("mthread.death.${_death_case}" PROPERTIES
            ENVIRONMENT "${MTHREAD_TEST_ENV}"
        )
    endif()
endforeach()

if(MTHREAD_NO_EXCEPTIONS)
    add_executable(mthread_test_no_except_parity unit/test_no_except_parity.cpp)
    target_link_libraries(mthread_test_no_except_parity PRIVATE mthread::mthread mthread::os)
    target_compile_features(mthread_test_no_except_parity PRIVATE cxx_std_23)
    set_target_properties(mthread_test_no_except_parity PROPERTIES
        CXX_EXTENSIONS OFF
        CXX_SCAN_FOR_MODULES ON
    )
    if(MSVC)
        target_compile_options(mthread_test_no_except_parity PRIVATE /EHs-c- /GR-)
        target_compile_definitions(mthread_test_no_except_parity PRIVATE _HAS_EXCEPTIONS=0)
    else()
        target_compile_options(mthread_test_no_except_parity PRIVATE -fno-exceptions -fno-rtti)
    endif()
    target_compile_definitions(mthread_test_no_except_parity PRIVATE
        "MTHREAD_ENABLE_DIAG=$<BOOL:${MTHREAD_ENABLE_DIAG}>"
        "MTHREAD_ENABLE_MEMORY=$<BOOL:${MTHREAD_ENABLE_MEMORY}>"
        "MTHREAD_ENABLE_CORO=$<BOOL:${MTHREAD_ENABLE_CORO}>"
        "MTHREAD_ENABLE_SIM=$<BOOL:${MTHREAD_ENABLE_SIM}>"
        "MTHREAD_ENABLE_MANAGER=$<BOOL:${MTHREAD_ENABLE_MANAGER}>"
    )
    mthread_apply_warnings(mthread_test_no_except_parity)
    mthread_apply_sanitizers(mthread_test_no_except_parity)

    add_test(NAME mthread.no_except_parity COMMAND mthread_test_no_except_parity)
    if(MTHREAD_TEST_ENV)
        set_tests_properties(mthread.no_except_parity PROPERTIES ENVIRONMENT "${MTHREAD_TEST_ENV}")
    endif()
endif()

if(NOT WIN32)
    find_package(Threads REQUIRED)
endif()

add_executable(mthread_litmus_chase_lev model_check/litmus_chase_lev.cpp)
target_include_directories(mthread_litmus_chase_lev PRIVATE "${PROJECT_SOURCE_DIR}/src/mthread/exec")
target_compile_features(mthread_litmus_chase_lev PRIVATE cxx_std_23)
mthread_apply_warnings(mthread_litmus_chase_lev)
mthread_apply_sanitizers(mthread_litmus_chase_lev)
if(NOT WIN32)
    target_link_libraries(mthread_litmus_chase_lev PRIVATE Threads::Threads)
endif()
add_test(NAME mthread.model_check.chase_lev COMMAND mthread_litmus_chase_lev)
if(MTHREAD_TEST_ENV)
    set_tests_properties(mthread.model_check.chase_lev PROPERTIES ENVIRONMENT "${MTHREAD_TEST_ENV}")
endif()

add_executable(mthread_litmus_eventcount model_check/litmus_eventcount.cpp)
target_include_directories(mthread_litmus_eventcount PRIVATE "${PROJECT_SOURCE_DIR}/src/mthread/exec")
target_compile_features(mthread_litmus_eventcount PRIVATE cxx_std_23)
mthread_apply_warnings(mthread_litmus_eventcount)
mthread_apply_sanitizers(mthread_litmus_eventcount)
if(NOT WIN32)
    target_link_libraries(mthread_litmus_eventcount PRIVATE Threads::Threads)
endif()
add_test(NAME mthread.model_check.eventcount COMMAND mthread_litmus_eventcount)
if(MTHREAD_TEST_ENV)
    set_tests_properties(mthread.model_check.eventcount PROPERTIES ENVIRONMENT "${MTHREAD_TEST_ENV}")
endif()

add_executable(mthread_litmus_eventcount_multi model_check/litmus_eventcount_multi.cpp)
target_include_directories(mthread_litmus_eventcount_multi PRIVATE "${PROJECT_SOURCE_DIR}/src/mthread/exec")
target_compile_features(mthread_litmus_eventcount_multi PRIVATE cxx_std_23)
mthread_apply_warnings(mthread_litmus_eventcount_multi)
mthread_apply_sanitizers(mthread_litmus_eventcount_multi)
if(NOT WIN32)
    target_link_libraries(mthread_litmus_eventcount_multi PRIVATE Threads::Threads)
endif()
add_test(NAME mthread.model_check.eventcount_multi COMMAND mthread_litmus_eventcount_multi)
if(MTHREAD_TEST_ENV)
    set_tests_properties(mthread.model_check.eventcount_multi PROPERTIES
        ENVIRONMENT "${MTHREAD_TEST_ENV}"
    )
endif()

add_executable(mthread_litmus_spsc model_check/litmus_spsc.cpp)
target_include_directories(mthread_litmus_spsc PRIVATE "${PROJECT_SOURCE_DIR}/src/mthread/sync")
target_compile_features(mthread_litmus_spsc PRIVATE cxx_std_23)
mthread_apply_warnings(mthread_litmus_spsc)
mthread_apply_sanitizers(mthread_litmus_spsc)
if(NOT WIN32)
    target_link_libraries(mthread_litmus_spsc PRIVATE Threads::Threads)
endif()
add_test(NAME mthread.model_check.spsc COMMAND mthread_litmus_spsc)
if(MTHREAD_TEST_ENV)
    set_tests_properties(mthread.model_check.spsc PROPERTIES ENVIRONMENT "${MTHREAD_TEST_ENV}")
endif()

add_executable(mthread_litmus_oneshot model_check/litmus_oneshot.cpp)
target_include_directories(mthread_litmus_oneshot PRIVATE "${PROJECT_SOURCE_DIR}/src/mthread/sync")
target_compile_features(mthread_litmus_oneshot PRIVATE cxx_std_23)
mthread_apply_warnings(mthread_litmus_oneshot)
mthread_apply_sanitizers(mthread_litmus_oneshot)
if(NOT WIN32)
    target_link_libraries(mthread_litmus_oneshot PRIVATE Threads::Threads)
endif()
add_test(NAME mthread.model_check.oneshot COMMAND mthread_litmus_oneshot)
if(MTHREAD_TEST_ENV)
    set_tests_properties(mthread.model_check.oneshot PROPERTIES ENVIRONMENT "${MTHREAD_TEST_ENV}")
endif()

if(MTHREAD_ENABLE_SIM)
    add_subdirectory(sim)
endif()

add_subdirectory(compile_fail)
