cmake_minimum_required(VERSION 3.14)
project(logger LANGUAGES CXX)

find_package(Threads REQUIRED)

add_library(logger INTERFACE)
target_include_directories(logger INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_compile_features(logger INTERFACE cxx_std_17)
target_link_libraries(logger INTERFACE Threads::Threads)
