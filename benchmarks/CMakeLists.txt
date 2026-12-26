function(mthread_add_benchmark target_name source_file)
    add_executable("${target_name}" "${source_file}")
    target_link_libraries("${target_name}" PRIVATE mthread::mthread)
    mthread_apply_feature_options("${target_name}")
    mthread_apply_warnings("${target_name}")
    mthread_apply_sanitizers("${target_name}")
endfunction()

mthread_add_benchmark(mthread_bench_pool_scaling bench_pool_scaling.cpp)
