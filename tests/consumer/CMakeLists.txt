# CI check: a parent project consumes the library with add_subdirectory. It must get the
# prolink::prolink target and build no tests or examples of the library.
cmake_minimum_required(VERSION 3.16)
project(prolink_consumer LANGUAGES CXX)
add_subdirectory(../.. prolink)
add_executable(consumer main.cpp)
target_link_libraries(consumer PRIVATE prolink::prolink)
foreach(unwanted prolink_tests prolink_listener prolink_control_demo)
  if(TARGET ${unwanted})
    message(FATAL_ERROR "${unwanted} must not be built inside a parent project")
  endif()
endforeach()
