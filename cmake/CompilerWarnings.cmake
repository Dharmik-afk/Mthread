include_guard(GLOBAL)

function(mthread_apply_warnings target_name)
    cmake_parse_arguments(ARG "NO_WERROR" "" "" ${ARGN})
    set(_use_werror OFF)
    if(MTHREAD_WERROR AND NOT ARG_NO_WERROR)
        set(_use_werror ON)
    endif()

    if(MSVC)
        target_compile_options(${target_name} PRIVATE
            /W4
            /permissive-
            $<$<BOOL:${_use_werror}>:/WX>
        )
    else()
        target_compile_options(${target_name} PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Wconversion
            -Wsign-conversion
            -Wshadow
            -Wnon-virtual-dtor
            $<$<BOOL:${_use_werror}>:-Werror>
        )
    endif()
endfunction()
