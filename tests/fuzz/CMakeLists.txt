function(mthread_add_fuzz_target target_name source_file)
    add_executable("${target_name}" "${source_file}")
    target_compile_features("${target_name}" PRIVATE cxx_std_23)
    set_target_properties("${target_name}" PROPERTIES
        CXX_EXTENSIONS OFF
        CXX_SCAN_FOR_MODULES ON
    )
    mthread_apply_warnings("${target_name}")
    mthread_apply_sanitizers("${target_name}")
    # Link the LibFuzzer driver (main); library targets use -fsanitize=fuzzer-no-link.
    target_link_options("${target_name}" PRIVATE -fsanitize=fuzzer)
endfunction()

mthread_add_fuzz_target(mthread_fuzz_chase_lev fuzz_chase_lev.cpp)
target_include_directories(mthread_fuzz_chase_lev PRIVATE "${PROJECT_SOURCE_DIR}/src/mthread/exec")

mthread_add_fuzz_target(mthread_fuzz_queue fuzz_queue.cpp)
target_link_libraries(mthread_fuzz_queue PRIVATE mthread::mthread)
