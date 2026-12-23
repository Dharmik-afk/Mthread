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
    )
endfunction()

mthread_configure_mtest_target(mthread_test_bootstrap unit/test_bootstrap.cpp)
mthread_configure_mtest_target(mthread_test_layout unit/test_layout.cpp)
mthread_configure_mtest_target(mthread_test_core unit/test_core.cpp)
mthread_configure_mtest_target(mthread_test_sync unit/test_sync.cpp)
mthread_configure_mtest_target(mthread_test_exec unit/test_exec.cpp)

if(MTHREAD_NO_EXCEPTIONS)
    add_executable(mthread_test_no_except_parity unit/test_no_except_parity.cpp)
    target_link_libraries(mthread_test_no_except_parity PRIVATE mthread::mthread)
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
    )
    mthread_apply_warnings(mthread_test_no_except_parity)
    mthread_apply_sanitizers(mthread_test_no_except_parity)

    add_test(NAME mthread.no_except_parity COMMAND mthread_test_no_except_parity)
    if(MTHREAD_TEST_ENV)
        set_tests_properties(mthread.no_except_parity PROPERTIES ENVIRONMENT "${MTHREAD_TEST_ENV}")
    endif()
endif()

add_subdirectory(compile_fail)
