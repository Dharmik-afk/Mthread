include_guard(GLOBAL)

if(NOT CMAKE_GENERATOR MATCHES "^Ninja")
    message(FATAL_ERROR
        "Mthread requires a Ninja generator (Ninja or Ninja Multi-Config) for CMake 4.5+ `import std;` support. "
        "Current generator: '${CMAKE_GENERATOR}'."
    )
endif()

if(CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
    if(CMAKE_CXX_COMPILER_VERSION VERSION_LESS 19.1)
        message(FATAL_ERROR
            "Clang >= 19.1 is required for C++23 `import std;` support. "
            "Found: ${CMAKE_CXX_COMPILER_VERSION}."
        )
    endif()
elseif(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
    if(APPLE AND CMAKE_CXX_COMPILER_VERSION VERSION_LESS 16)
        message(FATAL_ERROR
            "GCC on macOS requires version >= 16 for CMake 4.5+ `import std;` support. "
            "Found: ${CMAKE_CXX_COMPILER_VERSION}."
        )
    elseif(CMAKE_CXX_COMPILER_VERSION VERSION_LESS 15)
        message(FATAL_ERROR
            "GCC requires version >= 15 for `import std;` support. "
            "Found: ${CMAKE_CXX_COMPILER_VERSION}."
        )
    endif()
elseif(CMAKE_CXX_COMPILER_ID STREQUAL "MSVC")
    if(CMAKE_CXX_COMPILER_VERSION VERSION_LESS 19.36)
        message(FATAL_ERROR
            "MSVC toolset >= 14.36 (compiler >= 19.36) is required for `import std;` support. "
            "Found: ${CMAKE_CXX_COMPILER_VERSION}."
        )
    endif()
else()
    message(WARNING
        "Untested compiler '${CMAKE_CXX_COMPILER_ID}' (${CMAKE_CXX_COMPILER_VERSION}) for C++23 `import std;`."
    )
endif()

# Verify that CMake discovered C++23 stdlib module metadata (or was given CMAKE_CXX_STDLIB_MODULES_JSON).
if((NOT DEFINED CMAKE_CXX_COMPILER_IMPORT_STD OR NOT "23" IN_LIST CMAKE_CXX_COMPILER_IMPORT_STD)
    AND NOT CMAKE_CXX_STDLIB_MODULES_JSON)
    message(FATAL_ERROR
        "CMake failed to detect C++23 `import std;` metadata for ${CMAKE_CXX_COMPILER_ID} ${CMAKE_CXX_COMPILER_VERSION}.\n"
        "  CMAKE_CXX_COMPILER_IMPORT_STD = '${CMAKE_CXX_COMPILER_IMPORT_STD}'\n"
        "  CMAKE_CXX_STDLIB_MODULES_JSON = '${CMAKE_CXX_STDLIB_MODULES_JSON}'\n"
        "Verify your standard library module manifest exists and pass "
        "-DCMAKE_CXX_STDLIB_MODULES_JSON=/path/to/libc++.modules.json (or libstdc++.modules.json)."
    )
endif()
