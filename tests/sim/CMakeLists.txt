add_executable(mthread_sim_sweep test_sim_sweep.cpp)
target_link_libraries(mthread_sim_sweep PRIVATE mthread::mthread)
target_compile_definitions(mthread_sim_sweep PRIVATE
    "MTHREAD_ENABLE_CORO=$<BOOL:${MTHREAD_ENABLE_CORO}>"
    "MTHREAD_ENABLE_MANAGER=$<BOOL:${MTHREAD_ENABLE_MANAGER}>"
)
mthread_apply_feature_options(mthread_sim_sweep)
mthread_apply_warnings(mthread_sim_sweep)
mthread_apply_sanitizers(mthread_sim_sweep)

add_test(NAME mthread.sim.sweep COMMAND mthread_sim_sweep)
if(MTHREAD_TEST_ENV)
    set_tests_properties(mthread.sim.sweep PROPERTIES ENVIRONMENT "${MTHREAD_TEST_ENV}")
endif()

add_executable(mthread_sim_coro_fairness test_coro_fairness.cpp)
target_link_libraries(mthread_sim_coro_fairness PRIVATE mthread::mthread)
target_compile_definitions(mthread_sim_coro_fairness PRIVATE
    "MTHREAD_ENABLE_CORO=$<BOOL:${MTHREAD_ENABLE_CORO}>"
    "MTHREAD_ENABLE_MANAGER=$<BOOL:${MTHREAD_ENABLE_MANAGER}>"
)
mthread_apply_feature_options(mthread_sim_coro_fairness)
mthread_apply_warnings(mthread_sim_coro_fairness)
mthread_apply_sanitizers(mthread_sim_coro_fairness)

add_test(NAME mthread.sim.coro_fairness COMMAND mthread_sim_coro_fairness)
if(MTHREAD_TEST_ENV)
    set_tests_properties(mthread.sim.coro_fairness PROPERTIES ENVIRONMENT "${MTHREAD_TEST_ENV}")
endif()
