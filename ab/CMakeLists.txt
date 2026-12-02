cmake_minimum_required(VERSION 3.25)
project(rpp_ab CXX)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if(WIN32)
    add_executable(win_calls win_calls.cpp)
endif()

add_subdirectory(${RECPP_DIR} recpp)
add_executable(bench_paths bench_paths.cpp)
target_link_libraries(bench_paths ReCpp)
if(MSVC) # ReCpp builds Debug with the release CRT, so the driver must match
    set_target_properties(bench_paths PROPERTIES MSVC_RUNTIME_LIBRARY MultiThreadedDLL)
    target_compile_definitions(bench_paths PRIVATE _ITERATOR_DEBUG_LEVEL=0)
endif()
