cmake_minimum_required(VERSION 4.5)

project(MthreadInstallConsumer LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_CXX_SCAN_FOR_MODULES ON)

find_package(Mthread CONFIG REQUIRED)

add_executable(mthread_install_consumer main.cpp)
target_link_libraries(mthread_install_consumer PRIVATE mthread::mthread)
target_compile_features(mthread_install_consumer PRIVATE cxx_std_23)
set_target_properties(mthread_install_consumer PROPERTIES
    CXX_EXTENSIONS OFF
    CXX_SCAN_FOR_MODULES ON
)
if(MSVC)
    target_compile_options(mthread_install_consumer PRIVATE /W4 /WX /permissive- /wd4251 /wd4275 /wd4324)
else()
    target_compile_options(mthread_install_consumer PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wsign-conversion -Wshadow -Werror
    )
endif()
