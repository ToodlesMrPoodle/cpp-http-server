cmake_minimum_required(VERSION 3.16)
project(http_server VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()

# e.g. -DSANITIZE=thread,undefined  or  -DSANITIZE=address,undefined
set(SANITIZE "" CACHE STRING "Comma-separated list of -fsanitize= checks (empty = off)")

find_package(Threads REQUIRED)

add_executable(http_server
    src/main.cpp
    src/server.cpp
    src/thread_pool.cpp
    src/http_request.cpp
    src/http_response.cpp
)

target_include_directories(http_server PRIVATE ${CMAKE_SOURCE_DIR}/include)
target_compile_options(http_server PRIVATE -Wall -Wextra -Wpedantic -Wshadow -Wconversion)
target_link_libraries(http_server PRIVATE Threads::Threads)

if(SANITIZE)
    message(STATUS "Sanitizers enabled: ${SANITIZE}")
    target_compile_options(http_server PRIVATE -fsanitize=${SANITIZE} -fno-omit-frame-pointer -g)
    target_link_options(http_server PRIVATE -fsanitize=${SANITIZE})
endif()
