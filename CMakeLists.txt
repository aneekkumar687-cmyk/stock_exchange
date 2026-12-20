cmake_minimum_required(VERSION 3.20)
project(minix LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)   # benchmarks are meaningless in Debug
endif()

option(MINIX_ENABLE_SANITIZERS "Enable AddressSanitizer and UndefinedBehaviorSanitizer" OFF)

find_package(Threads REQUIRED)

add_library(minix INTERFACE)
target_include_directories(minix INTERFACE src)
target_compile_features(minix INTERFACE cxx_std_20)
target_compile_options(minix INTERFACE -Wall -Wextra -Wpedantic -fno-exceptions)
target_link_libraries(minix INTERFACE Threads::Threads)

if(MINIX_ENABLE_SANITIZERS)
  if(MSVC)
    target_compile_options(minix INTERFACE /fsanitize=address)
  else()
    target_compile_options(minix INTERFACE -fsanitize=address,undefined -fno-omit-frame-pointer)
    target_link_options(minix INTERFACE -fsanitize=address,undefined)
  endif()
endif()

add_executable(exchange              src/exchange_main.cpp)
add_executable(replay                tools/replay.cpp)
add_executable(bench                 tools/bench.cpp)
add_executable(liquidity_bot         tools/liquidity_bot.cpp)
add_executable(trader_terminal       tools/trader_terminal.cpp)
add_executable(test_order_book       tests/test_order_book.cpp)
add_executable(test_core_and_journal tests/test_core_and_journal.cpp)

foreach(t exchange replay bench liquidity_bot trader_terminal test_order_book test_core_and_journal)
  target_link_libraries(${t} PRIVATE minix)
endforeach()

enable_testing()
add_test(NAME order_book       COMMAND test_order_book)
add_test(NAME core_and_journal COMMAND test_core_and_journal)
