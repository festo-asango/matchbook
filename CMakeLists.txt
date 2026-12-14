cmake_minimum_required(VERSION 3.16)
project(matchbook VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release)
endif()

option(MATCHBOOK_WERROR "Treat warnings as errors" OFF)
option(MATCHBOOK_SANITIZE "Build with AddressSanitizer + UBSan" OFF)

add_library(matchbook src/order_book.cpp)
target_include_directories(matchbook PUBLIC include)

if(MSVC)
  target_compile_options(matchbook PUBLIC /W4 $<$<BOOL:${MATCHBOOK_WERROR}>:/WX>)
else()
  target_compile_options(matchbook PUBLIC -Wall -Wextra -Wpedantic -Wshadow -Wconversion
                         $<$<BOOL:${MATCHBOOK_WERROR}>:-Werror>)
  if(MATCHBOOK_SANITIZE)
    target_compile_options(matchbook PUBLIC -fsanitize=address,undefined -fno-omit-frame-pointer)
    target_link_options(matchbook PUBLIC -fsanitize=address,undefined)
  endif()
endif()

add_executable(matchbook_tests tests/test_main.cpp)
target_link_libraries(matchbook_tests PRIVATE matchbook)
target_include_directories(matchbook_tests PRIVATE tests)

add_executable(matchbook_bench bench/bench.cpp)
target_link_libraries(matchbook_bench PRIVATE matchbook)

add_executable(matchbook_replay src/replay.cpp)
target_link_libraries(matchbook_replay PRIVATE matchbook)

enable_testing()
add_test(NAME unit COMMAND matchbook_tests)
add_test(NAME replay_example
         COMMAND matchbook_replay ${CMAKE_CURRENT_SOURCE_DIR}/examples/session.txt)
