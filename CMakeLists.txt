cmake_minimum_required(VERSION 4.5)

file(READ "${CMAKE_CURRENT_SOURCE_DIR}/VERSION" _mthread_raw_version)
string(STRIP "${_mthread_raw_version}" MTHREAD_VERSION_STRING)
if(NOT MTHREAD_VERSION_STRING MATCHES "^(0|[1-9][0-9]*)\\.(0|[1-9][0-9]*)\\.(0|[1-9][0-9]*)$")
    message(FATAL_ERROR
        "Invalid VERSION file '${CMAKE_CURRENT_SOURCE_DIR}/VERSION': '${MTHREAD_VERSION_STRING}'. "
        "Expected strict SemVer MAJOR.MINOR.PATCH format (e.g., 0.0.1)."
    )
endif()

project(Mthread
    VERSION "${MTHREAD_VERSION_STRING}"
    DESCRIPTION "C++23 modules-first multithreading, synchronization, and worker pool library"
    LANGUAGES CXX
)

set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/VERSION"
)

# Guard global settings so FetchContent / add_subdirectory parents are never mutated.
if(PROJECT_IS_TOP_LEVEL)
    set(CMAKE_CXX_STANDARD 23)
    set(CMAKE_CXX_STANDARD_REQUIRED ON)
    set(CMAKE_CXX_EXTENSIONS OFF)
    set(CMAKE_CXX_SCAN_FOR_MODULES ON)
    set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
    include(CTest)
endif()

include(GNUInstallDirs)

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")
include(StdModuleConfig)
include(FeatureOptions)
include(CompilerWarnings)
include(Sanitizers)
include(PlatformBackends)

set(MTHREAD_GENERATED_SRC_DIR "${CMAKE_CURRENT_BINARY_DIR}/generated/src")
set(MTHREAD_GENERATED_INCLUDE_DIR "${CMAKE_CURRENT_BINARY_DIR}/generated/include")

configure_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/include/mthread/version.hpp.in"
    "${MTHREAD_GENERATED_INCLUDE_DIR}/mthread/version.hpp"
    @ONLY
)

if(MTHREAD_ENABLE_MEMORY)
    set(MTHREAD_MEMORY_EXPORTS "export import mthread.memory;")
else()
    set(MTHREAD_MEMORY_EXPORTS "// mthread.memory disabled (MTHREAD_ENABLE_MEMORY=OFF)")
endif()
if(MTHREAD_ENABLE_CORO)
    set(MTHREAD_CORO_EXPORTS "export import mthread.coro;")
else()
    set(MTHREAD_CORO_EXPORTS "// mthread.coro disabled (MTHREAD_ENABLE_CORO=OFF)")
endif()
if(MTHREAD_ENABLE_SIM)
    set(MTHREAD_SIM_EXPORTS "export import mthread.sim;")
else()
    set(MTHREAD_SIM_EXPORTS "// mthread.sim disabled (MTHREAD_ENABLE_SIM=OFF)")
endif()
if(MTHREAD_ENABLE_DIAG)
    set(MTHREAD_DIAG_EXPORTS "export import mthread.diag;")
else()
    set(MTHREAD_DIAG_EXPORTS "// mthread.diag disabled (MTHREAD_ENABLE_DIAG=OFF)")
endif()
if(MTHREAD_ENABLE_MANAGER)
    set(MTHREAD_MANAGER_EXPORTS "export import mthread.manager;")
else()
    set(MTHREAD_MANAGER_EXPORTS "// mthread.manager disabled (MTHREAD_ENABLE_MANAGER=OFF)")
endif()

configure_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/src/mthread/mthread.cppm.in"
    "${MTHREAD_GENERATED_SRC_DIR}/mthread/mthread.cppm"
    @ONLY
)

function(mthread_configure_submodule target_name export_name macro_prefix)
    mthread_apply_feature_options(${target_name})
    mthread_apply_warnings(${target_name})
    mthread_apply_sanitizers(${target_name})
    set_target_properties(${target_name} PROPERTIES EXPORT_NAME "${export_name}")
    target_compile_definitions(${target_name} PRIVATE "${macro_prefix}_EXPORTS")
    get_target_property(_mthread_target_type ${target_name} TYPE)
    if(_mthread_target_type STREQUAL "SHARED_LIBRARY")
        target_compile_definitions(${target_name} PUBLIC "${macro_prefix}_SHARED")
    endif()
endfunction()

set(_mthread_install_targets)

# --- mthread.time (private support module; never re-exported publicly) ---
add_library(mthread_time)
add_library(mthread::time ALIAS mthread_time)

target_sources(mthread_time
    PUBLIC
        FILE_SET CXX_MODULES
        BASE_DIRS src
        FILES
            src/mthread/time/time.cppm
    PRIVATE
        src/mthread/time/time.cpp
)
target_include_directories(mthread_time
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<BUILD_INTERFACE:${MTHREAD_GENERATED_INCLUDE_DIR}>
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)
mthread_configure_submodule(mthread_time time MTHREAD_TIME)
list(APPEND _mthread_install_targets mthread_time)

# --- mthread.fn (private support module; never re-exported publicly) ---
add_library(mthread_fn)
add_library(mthread::fn ALIAS mthread_fn)

target_sources(mthread_fn
    PUBLIC
        FILE_SET CXX_MODULES
        BASE_DIRS src
        FILES
            src/mthread/fn/unique_fn.cppm
    PRIVATE
        src/mthread/fn/unique_fn.cpp
)
target_include_directories(mthread_fn
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<BUILD_INTERFACE:${MTHREAD_GENERATED_INCLUDE_DIR}>
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)
mthread_configure_submodule(mthread_fn fn MTHREAD_FN)
list(APPEND _mthread_install_targets mthread_fn)

# --- mthread.core ---
add_library(mthread_core)
add_library(mthread::core ALIAS mthread_core)

target_sources(mthread_core
    PUBLIC
        FILE_SET CXX_MODULES
        BASE_DIRS src
        FILES
            src/mthread/core/core.cppm
            src/mthread/core/cache_line.cppm
            src/mthread/core/time.cppm
            src/mthread/core/result.cppm
            src/mthread/core/stop.cppm
    PUBLIC
        FILE_SET HEADERS
        BASE_DIRS include "${MTHREAD_GENERATED_INCLUDE_DIR}"
        FILES
            include/mthread/macros.hpp
            "${MTHREAD_GENERATED_INCLUDE_DIR}/mthread/version.hpp"
    PRIVATE
        src/mthread/core/core.cpp
        src/mthread/core/arch.cpp
        src/mthread/core/stop.cpp
)
target_include_directories(mthread_core
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<BUILD_INTERFACE:${MTHREAD_GENERATED_INCLUDE_DIR}>
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)
target_link_libraries(mthread_core PUBLIC mthread::time mthread::fn)
mthread_configure_submodule(mthread_core core MTHREAD_CORE)

if(PROJECT_IS_TOP_LEVEL AND MTHREAD_UPDATE_COMPILE_COMMANDS)
    add_custom_target(mthread_compile_commands_symlink ALL
        COMMAND "${CMAKE_COMMAND}"
            "-DSOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}"
            "-DBINARY_DIR=${CMAKE_CURRENT_BINARY_DIR}"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/UpdateCompileCommands.cmake"
        COMMENT "Updating build/compile_commands.json symlink"
        VERBATIM
    )
    add_dependencies(mthread_core mthread_compile_commands_symlink)
endif()

list(APPEND _mthread_install_targets mthread_core)

# --- mthread.wait (private support module; never re-exported publicly) ---
add_library(mthread_wait)
add_library(mthread::wait ALIAS mthread_wait)

target_sources(mthread_wait
    PUBLIC
        FILE_SET CXX_MODULES
        BASE_DIRS src
        FILES
            src/mthread/wait/wait.cppm
    PRIVATE
        src/mthread/wait/wait.cpp
)
target_link_libraries(mthread_wait PUBLIC mthread::core)
mthread_configure_submodule(mthread_wait wait MTHREAD_WAIT)
list(APPEND _mthread_install_targets mthread_wait)

# --- mthread.os (private support module; never re-exported publicly) ---
add_library(mthread_os)
add_library(mthread::os ALIAS mthread_os)

target_sources(mthread_os
    PUBLIC
        FILE_SET CXX_MODULES
        BASE_DIRS src
        FILES
            src/mthread/os/os.cppm
    PRIVATE
        src/mthread/os/thread.cpp
        src/mthread/os/affinity.cpp
)
target_link_libraries(mthread_os PUBLIC mthread::fn)
target_compile_definitions(mthread_os PRIVATE "MTHREAD_HAS_LIBNUMA=${MTHREAD_HAS_LIBNUMA}")
if(MTHREAD_HAS_LIBNUMA)
    target_link_libraries(mthread_os PRIVATE numa)
endif()
if(NOT WIN32)
    find_package(Threads REQUIRED)
    target_link_libraries(mthread_os PRIVATE Threads::Threads)
endif()
mthread_configure_submodule(mthread_os os MTHREAD_OS)
list(APPEND _mthread_install_targets mthread_os)

# --- mthread.sync ---
add_library(mthread_sync)
add_library(mthread::sync ALIAS mthread_sync)

target_sources(mthread_sync
    PUBLIC
        FILE_SET CXX_MODULES
        BASE_DIRS src
        FILES
            src/mthread/sync/sync.cppm
            src/mthread/sync/lock.cppm
            src/mthread/sync/rw_lock.cppm
            src/mthread/sync/guarded.cppm
            src/mthread/sync/limit.cppm
            src/mthread/sync/latch.cppm
            src/mthread/sync/barrier.cppm
            src/mthread/sync/sharded_counter.cppm
            src/mthread/sync/queue.cppm
            src/mthread/sync/spsc_queue.cppm
            src/mthread/sync/oneshot.cppm
            src/mthread/sync/watch.cppm
            src/mthread/sync/event.cppm
    PRIVATE
        src/mthread/sync/sync.cpp
)
# Keep spsc_ring.hpp / oneshot_ctrl.hpp private to mthread_sync (never installed or exported).
target_include_directories(mthread_sync PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src/mthread/sync")
target_link_libraries(mthread_sync PUBLIC mthread::core mthread::wait)
mthread_configure_submodule(mthread_sync sync MTHREAD_SYNC)
list(APPEND _mthread_install_targets mthread_sync)

# --- mthread.exec ---
add_library(mthread_exec)
add_library(mthread::exec ALIAS mthread_exec)

target_sources(mthread_exec
    PUBLIC
        FILE_SET CXX_MODULES
        BASE_DIRS src
        FILES
            src/mthread/exec/exec.cppm
            src/mthread/exec/task.cppm
            src/mthread/exec/scope.cppm
            src/mthread/exec/worker_pool.cppm
    PRIVATE
        src/mthread/exec/exec.cpp
)
# Keep chase_lev.hpp / eventcount.hpp private to mthread_exec (never installed or exported).
target_include_directories(mthread_exec PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src/mthread/exec")
target_link_libraries(mthread_exec
    PUBLIC mthread::core mthread::time mthread::fn mthread::wait mthread::os
)
if(NOT WIN32)
    find_package(Threads REQUIRED)
    target_link_libraries(mthread_exec PRIVATE Threads::Threads)
endif()
mthread_configure_submodule(mthread_exec exec MTHREAD_EXEC)
list(APPEND _mthread_install_targets mthread_exec)

# --- mthread.memory (optional public reclamation & slab module) ---
if(MTHREAD_ENABLE_MEMORY)
    add_library(mthread_memory)
    add_library(mthread::memory ALIAS mthread_memory)

    target_sources(mthread_memory
        PUBLIC
            FILE_SET CXX_MODULES
            BASE_DIRS src
            FILES
                src/mthread/memory/memory.cppm
                src/mthread/memory/slab.cppm
                src/mthread/memory/ebr.cppm
                src/mthread/memory/hazard_ptr.cppm
        PRIVATE
            src/mthread/memory/memory.cpp
            src/mthread/memory/slab.cpp
            src/mthread/memory/ebr.cpp
            src/mthread/memory/hazard_ptr.cpp
    )
    target_link_libraries(mthread_memory PUBLIC mthread::core)
    mthread_configure_submodule(mthread_memory memory MTHREAD_MEMORY)
    list(APPEND _mthread_install_targets mthread_memory)
endif()

# --- mthread.coro (optional coroutines, async sync, strands & combinators) ---
if(MTHREAD_ENABLE_CORO)
    add_library(mthread_coro)
    add_library(mthread::coro ALIAS mthread_coro)

    target_sources(mthread_coro
        PUBLIC
            FILE_SET CXX_MODULES
            BASE_DIRS src
            FILES
                src/mthread/coro/coro.cppm
                src/mthread/coro/co_task.cppm
                src/mthread/coro/async_scope.cppm
                src/mthread/coro/sync_wait.cppm
                src/mthread/coro/stream.cppm
                src/mthread/coro/async_lock.cppm
                src/mthread/coro/async_limit.cppm
                src/mthread/coro/async_event.cppm
                src/mthread/coro/strand.cppm
                src/mthread/coro/combinators.cppm
        PRIVATE
            src/mthread/coro/coro.cpp
            src/mthread/coro/coro_timer.cpp
    )
    target_link_libraries(mthread_coro PUBLIC mthread::core mthread::exec)
    mthread_configure_submodule(mthread_coro coro MTHREAD_CORO)
    list(APPEND _mthread_install_targets mthread_coro)
endif()

# --- mthread.sim (optional deterministic simulation module) ---
if(MTHREAD_ENABLE_SIM)
    if(MTHREAD_ENABLE_CORO)
        set(MTHREAD_SIM_CORO_EXPORTS "export import mthread.coro;")
    else()
        set(MTHREAD_SIM_CORO_EXPORTS "// mthread.coro disabled (MTHREAD_ENABLE_CORO=OFF)")
    endif()
    if(MTHREAD_ENABLE_MANAGER)
        set(MTHREAD_SIM_MANAGER_EXPORTS "export import :manager;")
    else()
        set(MTHREAD_SIM_MANAGER_EXPORTS "// mthread.sim:manager disabled (MTHREAD_ENABLE_MANAGER=OFF)")
    endif()
    configure_file(
        "${CMAKE_CURRENT_SOURCE_DIR}/src/mthread/sim/sim.cppm.in"
        "${MTHREAD_GENERATED_SRC_DIR}/mthread/sim/sim.cppm"
        @ONLY
    )

    set(_mthread_sim_modules
        "${MTHREAD_GENERATED_SRC_DIR}/mthread/sim/sim.cppm"
        src/mthread/sim/clock.cppm
        src/mthread/sim/faults.cppm
        src/mthread/sim/scheduler.cppm
    )
    if(MTHREAD_ENABLE_MANAGER)
        list(APPEND _mthread_sim_modules src/mthread/sim/manager.cppm)
    endif()

    add_library(mthread_sim)
    add_library(mthread::sim ALIAS mthread_sim)

    target_sources(mthread_sim
        PUBLIC
            FILE_SET CXX_MODULES
            BASE_DIRS src "${MTHREAD_GENERATED_SRC_DIR}"
            FILES
                ${_mthread_sim_modules}
        PRIVATE
            src/mthread/sim/sim.cpp
    )
    target_link_libraries(mthread_sim PUBLIC mthread::core mthread::time mthread::fn mthread::exec)
    if(MTHREAD_ENABLE_CORO)
        target_link_libraries(mthread_sim PUBLIC mthread::coro)
    endif()
    target_compile_definitions(mthread_sim PUBLIC
        "MTHREAD_ENABLE_CORO=$<BOOL:${MTHREAD_ENABLE_CORO}>"
    )
    mthread_configure_submodule(mthread_sim sim MTHREAD_SIM)
    list(APPEND _mthread_install_targets mthread_sim)
endif()

# --- mthread.diag ---
if(MTHREAD_ENABLE_DIAG)
    add_library(mthread_diag)
    add_library(mthread::diag ALIAS mthread_diag)

    target_sources(mthread_diag
        PUBLIC
            FILE_SET CXX_MODULES
            BASE_DIRS src
            FILES
                src/mthread/diag/diag.cppm
                src/mthread/diag/stacktrace.cppm
                src/mthread/diag/formatters.cppm
        PRIVATE
            src/mthread/diag/diag.cpp
            src/mthread/diag/stacktrace.cpp
    )
    target_link_libraries(mthread_diag PUBLIC mthread::core mthread::exec)
    target_compile_definitions(mthread_diag PRIVATE
        "MTHREAD_HAS_STD_STACKTRACE=${MTHREAD_HAS_STD_STACKTRACE}"
        "MTHREAD_HAS_UNWIND_BACKTRACE=${MTHREAD_HAS_UNWIND_BACKTRACE}"
        "MTHREAD_HAS_DLADDR=${MTHREAD_HAS_DLADDR}"
        "MTHREAD_HAS_CXXABI=${MTHREAD_HAS_CXXABI}"
        "MTHREAD_HAS_CAPTURE_STACK_BACK_TRACE=${MTHREAD_HAS_CAPTURE_STACK_BACK_TRACE}"
    )
    if(MTHREAD_HAS_DLADDR AND CMAKE_DL_LIBS)
        target_link_libraries(mthread_diag PRIVATE ${CMAKE_DL_LIBS})
    endif()
    mthread_configure_submodule(mthread_diag diag MTHREAD_DIAG)
    list(APPEND _mthread_install_targets mthread_diag)
endif()

# --- mthread.manager (optional leaf runtime policy layer; public modules only) ---
if(MTHREAD_ENABLE_MANAGER)
    if(MTHREAD_ENABLE_CORO)
        set(MTHREAD_MANAGER_CORO_EXPORTS "export import :coro;")
    else()
        set(MTHREAD_MANAGER_CORO_EXPORTS "// mthread.manager:coro disabled (MTHREAD_ENABLE_CORO=OFF)")
    endif()
    configure_file(
        "${CMAKE_CURRENT_SOURCE_DIR}/src/mthread/manager/manager.cppm.in"
        "${MTHREAD_GENERATED_SRC_DIR}/mthread/manager/manager.cppm"
        @ONLY
    )

    set(_mthread_manager_modules
        "${MTHREAD_GENERATED_SRC_DIR}/mthread/manager/manager.cppm"
        src/mthread/manager/topology.cppm
        src/mthread/manager/options.cppm
        src/mthread/manager/tracking.cppm
        src/mthread/manager/admission.cppm
        src/mthread/manager/shutdown.cppm
        src/mthread/manager/runtime.cppm
    )
    if(MTHREAD_ENABLE_CORO)
        list(APPEND _mthread_manager_modules src/mthread/manager/coro.cppm)
    endif()

    add_library(mthread_manager)
    add_library(mthread::manager ALIAS mthread_manager)

    target_sources(mthread_manager
        PUBLIC
            FILE_SET CXX_MODULES
            BASE_DIRS src "${MTHREAD_GENERATED_SRC_DIR}"
            FILES
                ${_mthread_manager_modules}
        PRIVATE
            src/mthread/manager/manager.cpp
    )
    target_link_libraries(mthread_manager PUBLIC mthread::core mthread::sync mthread::exec)
    if(MTHREAD_ENABLE_CORO)
        target_link_libraries(mthread_manager PUBLIC mthread::coro)
    endif()
    target_compile_definitions(mthread_manager PUBLIC
        "MTHREAD_ENABLE_CORO=$<BOOL:${MTHREAD_ENABLE_CORO}>"
    )
    mthread_configure_submodule(mthread_manager manager MTHREAD_MANAGER)
    list(APPEND _mthread_install_targets mthread_manager)
endif()

# --- mthread (thin umbrella module) ---
add_library(mthread)
add_library(mthread::mthread ALIAS mthread)

target_sources(mthread
    PUBLIC
        FILE_SET CXX_MODULES
        BASE_DIRS src "${MTHREAD_GENERATED_SRC_DIR}"
        FILES
            "${MTHREAD_GENERATED_SRC_DIR}/mthread/mthread.cppm"
    PRIVATE
        src/mthread/mthread.cpp
)
target_link_libraries(mthread PUBLIC mthread::core mthread::sync mthread::exec)
if(MTHREAD_ENABLE_MEMORY)
    target_link_libraries(mthread PUBLIC mthread::memory)
endif()
if(MTHREAD_ENABLE_CORO)
    target_link_libraries(mthread PUBLIC mthread::coro)
endif()
if(MTHREAD_ENABLE_SIM)
    target_link_libraries(mthread PUBLIC mthread::sim)
endif()
if(MTHREAD_ENABLE_DIAG)
    target_link_libraries(mthread PUBLIC mthread::diag)
endif()
if(MTHREAD_ENABLE_MANAGER)
    target_link_libraries(mthread PUBLIC mthread::manager)
endif()
mthread_configure_submodule(mthread mthread MTHREAD)
list(APPEND _mthread_install_targets mthread)

if(MTHREAD_BUILD_TESTS AND BUILD_TESTING)
    add_subdirectory(tests)
endif()

if(MTHREAD_BUILD_EXAMPLES)
    add_subdirectory(examples)
endif()

if(MTHREAD_BUILD_BENCHMARKS)
    add_subdirectory(benchmarks)
endif()

if(MTHREAD_BUILD_FUZZ)
    if(NOT MTHREAD_SANITIZER STREQUAL "LibFuzzer")
        message(FATAL_ERROR "MTHREAD_BUILD_FUZZ=ON requires MTHREAD_SANITIZER=LibFuzzer.")
    endif()
    add_subdirectory(tests/fuzz)
endif()

if(MTHREAD_INSTALL)
    include(CMakePackageConfigHelpers)

    install(TARGETS ${_mthread_install_targets}
        EXPORT MthreadTargets
        ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}"
        LIBRARY DESTINATION "${CMAKE_INSTALL_LIBDIR}"
        RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}"
        FILE_SET CXX_MODULES DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/Mthread/cxx-modules"
        FILE_SET HEADERS DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}"
    )

    install(EXPORT MthreadTargets
        FILE MthreadTargets.cmake
        NAMESPACE mthread::
        CXX_MODULES_DIRECTORY cxx-modules
        DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/Mthread"
    )

    configure_package_config_file(
        "${CMAKE_CURRENT_SOURCE_DIR}/cmake/MthreadConfig.cmake.in"
        "${CMAKE_CURRENT_BINARY_DIR}/MthreadConfig.cmake"
        INSTALL_DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/Mthread"
    )

    write_basic_package_version_file(
        "${CMAKE_CURRENT_BINARY_DIR}/MthreadConfigVersion.cmake"
        VERSION "${PROJECT_VERSION}"
        COMPATIBILITY SameMinorVersion
    )

    install(FILES
        "${CMAKE_CURRENT_BINARY_DIR}/MthreadConfig.cmake"
        "${CMAKE_CURRENT_BINARY_DIR}/MthreadConfigVersion.cmake"
        DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/Mthread"
    )
endif()
