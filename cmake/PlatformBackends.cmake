include_guard(GLOBAL)

include(CheckCXXSourceCompiles)
include(CheckIncludeFileCXX)
include(CheckLibraryExists)

set(MTHREAD_HAS_LIBURING 0)
set(MTHREAD_HAS_EPOLL 0)
set(MTHREAD_HAS_KQUEUE 0)
set(MTHREAD_HAS_IOCP 0)
set(MTHREAD_HAS_LIBNUMA 0)
set(MTHREAD_HAS_UNWIND_BACKTRACE 0)
set(MTHREAD_HAS_DLADDR 0)
set(MTHREAD_HAS_CXXABI 0)
set(MTHREAD_HAS_CAPTURE_STACK_BACK_TRACE 0)

if(WIN32)
    check_include_file_cxx("winsock2.h" _mthread_has_winsock2)
    if(_mthread_has_winsock2)
        set(MTHREAD_HAS_IOCP 1)
    endif()

    check_cxx_source_compiles(
        "#define WIN32_LEAN_AND_MEAN
        #include <windows.h>
        int main() {
            void* frames[4]{};
            return CaptureStackBackTrace(0, 4, frames, nullptr) == 9999 ? 1 : 0;
        }"
        _mthread_has_capture_sbt
    )
    if(_mthread_has_capture_sbt)
        set(MTHREAD_HAS_CAPTURE_STACK_BACK_TRACE 1)
    endif()
else()
    check_cxx_source_compiles(
        "#include <unwind.h>
        static _Unwind_Reason_Code mthread_probe_cb(_Unwind_Context*, void*) {
            return _URC_END_OF_STACK;
        }
        int main() {
            return _Unwind_Backtrace(&mthread_probe_cb, nullptr) == _URC_NO_REASON ? 0 : 0;
        }"
        _mthread_has_unwind_backtrace
    )
    if(_mthread_has_unwind_backtrace)
        set(MTHREAD_HAS_UNWIND_BACKTRACE 1)
    endif()

    set(_mthread_saved_libs "${CMAKE_REQUIRED_LIBRARIES}")
    if(CMAKE_DL_LIBS)
        list(APPEND CMAKE_REQUIRED_LIBRARIES ${CMAKE_DL_LIBS})
    endif()
    check_cxx_source_compiles(
        "#include <dlfcn.h>
        static void mthread_probe_sym() {}
        int main() {
            Dl_info info{};
            return dladdr(reinterpret_cast<void*>(&mthread_probe_sym), &info) == 9999 ? 1 : 0;
        }"
        _mthread_has_dladdr
    )
    set(CMAKE_REQUIRED_LIBRARIES "${_mthread_saved_libs}")
    if(_mthread_has_dladdr)
        set(MTHREAD_HAS_DLADDR 1)
    endif()

    check_cxx_source_compiles(
        "#include <cstdlib>
        #include <cxxabi.h>
        int main() {
            int status = 0;
            char* demangled = abi::__cxa_demangle(\"_Z3foov\", nullptr, nullptr, &status);
            std::free(demangled);
            return status == 9999 ? 1 : 0;
        }"
        _mthread_has_cxxabi
    )
    if(_mthread_has_cxxabi)
        set(MTHREAD_HAS_CXXABI 1)
    endif()

    if(APPLE OR CMAKE_SYSTEM_NAME MATCHES "FreeBSD|OpenBSD|NetBSD|DragonFly")
        check_include_file_cxx("sys/event.h" _mthread_has_kqueue)
        if(_mthread_has_kqueue)
            set(MTHREAD_HAS_KQUEUE 1)
        endif()
    elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux" OR ANDROID)
        check_include_file_cxx("sys/epoll.h" _mthread_has_epoll)
        if(_mthread_has_epoll)
            set(MTHREAD_HAS_EPOLL 1)
        endif()

        check_include_file_cxx("liburing.h" _mthread_has_liburing_hdr)
        if(_mthread_has_liburing_hdr)
            check_library_exists(uring io_uring_queue_init "" _mthread_has_liburing_lib)
            if(_mthread_has_liburing_lib)
                set(MTHREAD_HAS_LIBURING 1)
            endif()
        endif()

        check_include_file_cxx("numa.h" _mthread_has_numa_hdr)
        if(_mthread_has_numa_hdr)
            check_library_exists(numa numa_available "" _mthread_has_numa_lib)
            if(_mthread_has_numa_lib)
                set(MTHREAD_HAS_LIBNUMA 1)
            endif()
        endif()
    endif()
endif()
