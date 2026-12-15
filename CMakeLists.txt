cmake_minimum_required(VERSION 3.24)
project(stock_exchange LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_library(exchange_core INTERFACE)
target_include_directories(exchange_core INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_compile_features(exchange_core INTERFACE cxx_std_20)

if(MSVC)
    target_compile_options(exchange_core INTERFACE /W4 /EHs-c- /O2)
else()
    target_compile_options(exchange_core INTERFACE -Wall -Wextra -Wpedantic -fno-exceptions -O3)
endif()

add_executable(stock_exchange src/main.cpp)
target_link_libraries(stock_exchange PRIVATE exchange_core)
