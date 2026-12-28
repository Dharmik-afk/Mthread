include_guard(GLOBAL)

include(CheckCXXSourceCompiles)

option(MTHREAD_NO_EXCEPTIONS "Build Mthread libraries with -fno-exceptions and -fno-rtti" OFF)
option(MTHREAD_ENABLE_MEMORY "Enable mthread.memory reclamation and slab module" ON)
option(MTHREAD_ENABLE_CORO "Enable mthread.coro coroutines module" ON)
option(MTHREAD_ENABLE_SIM "Enable mthread.sim deterministic simulation module" ON)
option(MTHREAD_ENABLE_MANAGER "Enable mthread.manager optional runtime policy module" ON)
option(MTHREAD_ENABLE_IO "Enable mthread.io async I/O module" ON)
option(MTHREAD_ENABLE_DIAG "Enable mthread.diag diagnostics module" ON)
option(MTHREAD_BUILD_TESTS "Build the Mthread test suite" "${PROJECT_IS_TOP_LEVEL}")
option(MTHREAD_BUILD_EXAMPLES "Build Mthread examples" "${PROJECT_IS_TOP_LEVEL}")
option(MTHREAD_BUILD_BENCHMARKS "Build Mthread benchmarks" OFF)
option(MTHREAD_BUILD_FUZZ "Build LibFuzzer harnesses under tests/fuzz/" OFF)
option(MTHREAD_UPDATE_COMPILE_COMMANDS
    "Update build/compile_commands.json symlink to this build directory"
    OFF
)
option(MTHREAD_INSTALL "Enable install rules for Mthread" "${PROJECT_IS_TOP_LEVEL}")
option(MTHREAD_WERROR "Treat compiler warnings as errors" OFF)

function(mthread_probe_cxx23_library_features)
    set(_saved_flags "${CMAKE_REQUIRED_FLAGS}")
    if(MSVC)
        set(CMAKE_REQUIRED_FLAGS "${_saved_flags} /std:c++23latest")
    else()
        set(CMAKE_REQUIRED_FLAGS "${_saved_flags} -std=c++23")
    endif()

    check_cxx_source_compiles(
        "#include <functional>
        int main() {
            std::move_only_function<int() const> fn = [] { return 1; };
            return fn() - 1;
        }"
        MTHREAD_HAS_STD_MOVE_ONLY_FUNCTION
    )

    check_cxx_source_compiles(
        "#include <stacktrace>
        int main() {
            auto st = std::stacktrace::current();
            return static_cast<int>(st.size() == 999999);
        }"
        MTHREAD_HAS_STD_STACKTRACE
    )

    check_cxx_source_compiles(
        "#include <mdspan>
        int main() {
            int data[4]{1, 2, 3, 4};
            std::mdspan<int, std::extents<int, 2, 2>> view(data);
            return view[0, 0] - 1;
        }"
        MTHREAD_HAS_STD_MDSPAN
    )

    set(CMAKE_REQUIRED_FLAGS "${_saved_flags}")

    if(NOT MTHREAD_HAS_STD_MOVE_ONLY_FUNCTION)
        set(MTHREAD_HAS_STD_MOVE_ONLY_FUNCTION 0 PARENT_SCOPE)
    endif()
    if(NOT MTHREAD_HAS_STD_STACKTRACE)
        set(MTHREAD_HAS_STD_STACKTRACE 0 PARENT_SCOPE)
    endif()
    if(NOT MTHREAD_HAS_STD_MDSPAN)
        set(MTHREAD_HAS_STD_MDSPAN 0 PARENT_SCOPE)
    endif()
endfunction()

mthread_probe_cxx23_library_features()

function(mthread_apply_feature_options target_name)
    target_compile_features(${target_name} PUBLIC cxx_std_23)
    set_target_properties(${target_name} PROPERTIES
        CXX_EXTENSIONS OFF
        CXX_SCAN_FOR_MODULES ON
        CXX_VISIBILITY_PRESET hidden
        VISIBILITY_INLINES_HIDDEN ON
        POSITION_INDEPENDENT_CODE ON
    )

    if(MTHREAD_NO_EXCEPTIONS)
        target_compile_definitions(${target_name} PUBLIC MTHREAD_NO_EXCEPTIONS=1)
        if(MSVC)
            target_compile_options(${target_name} PRIVATE /EHs-c- /GR-)
            target_compile_definitions(${target_name} PRIVATE _HAS_EXCEPTIONS=0)
        else()
            target_compile_options(${target_name} PRIVATE -fno-exceptions -fno-rtti)
            if(MTHREAD_ENABLE_DIAG AND MTHREAD_HAS_UNWIND_BACKTRACE AND NOT MTHREAD_HAS_STD_STACKTRACE)
                target_compile_options(${target_name} PRIVATE -funwind-tables)
            endif()
        endif()
    else()
        target_compile_definitions(${target_name} PUBLIC MTHREAD_NO_EXCEPTIONS=0)
    endif()
endfunction()
