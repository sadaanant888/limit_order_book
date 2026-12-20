cmake_minimum_required(VERSION 3.20)
project(LimitOrderBook LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(ENABLE_SANITIZERS "Enable ASan and UBSan" OFF)

add_library(lob_engine
    src/order_book.cpp
    src/fast_order_book.cpp
)
target_include_directories(lob_engine PUBLIC include)
target_compile_options(lob_engine PRIVATE -Wall -Wextra -Wpedantic)

if(ENABLE_SANITIZERS)
    target_compile_options(lob_engine PUBLIC -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer)
    target_link_options(lob_engine PUBLIC -fsanitize=address,undefined)
endif()

add_executable(lob_app src/main.cpp)
target_link_libraries(lob_app PRIVATE lob_engine)

enable_testing()
add_executable(lob_tests tests/test_main.cpp)
target_link_libraries(lob_tests PRIVATE lob_engine)
add_test(NAME LimitOrderBookTests COMMAND lob_tests)

add_executable(lob_bench benchmarks/benchmark_main.cpp)
target_link_libraries(lob_bench PRIVATE lob_engine)
