function(mthread_add_example target_name source_file)
    add_executable("${target_name}" "${source_file}")
    target_link_libraries("${target_name}" PRIVATE mthread::mthread)
    mthread_apply_feature_options("${target_name}")
    mthread_apply_warnings("${target_name}")
    mthread_apply_sanitizers("${target_name}")
endfunction()

mthread_add_example(mthread_example_tasks 01_tasks_and_cancellation.cpp)
mthread_add_example(mthread_example_worker_pool 02_worker_pool.cpp)
mthread_add_example(mthread_example_sync 03_sync_primitives.cpp)
mthread_add_example(mthread_example_queue 04_producer_consumer_queue.cpp)
if(MTHREAD_ENABLE_MANAGER)
    mthread_add_example(mthread_example_manager 05_manager_and_channels.cpp)
endif()
if(MTHREAD_ENABLE_CORO)
    mthread_add_example(mthread_example_coro 07_coroutines_and_scopes.cpp)
    target_compile_definitions(mthread_example_coro PRIVATE
        "MTHREAD_ENABLE_CORO=$<BOOL:${MTHREAD_ENABLE_CORO}>"
        "MTHREAD_ENABLE_MANAGER=$<BOOL:${MTHREAD_ENABLE_MANAGER}>"
    )
endif()
if(MTHREAD_ENABLE_SIM)
    mthread_add_example(mthread_example_sim 06_deterministic_sim.cpp)
    target_compile_definitions(mthread_example_sim PRIVATE
        "MTHREAD_ENABLE_MANAGER=$<BOOL:${MTHREAD_ENABLE_MANAGER}>"
        "MTHREAD_ENABLE_CORO=$<BOOL:${MTHREAD_ENABLE_CORO}>"
    )
endif()
if(MTHREAD_ENABLE_MEMORY)
    mthread_add_example(mthread_example_memory 08_memory_reclamation.cpp)
    target_compile_definitions(mthread_example_memory PRIVATE
        "MTHREAD_ENABLE_MEMORY=$<BOOL:${MTHREAD_ENABLE_MEMORY}>"
    )
endif()
