CXX := clang++
COMMON_FLAGS := -std=c++20 -Wall -Wextra -Wpedantic -Iinclude
RELEASE_FLAGS := $(COMMON_FLAGS) -O3 -DNDEBUG
UBSAN_FLAGS := $(COMMON_FLAGS) -O1 -g -fsanitize=undefined -fno-omit-frame-pointer
SANITIZE_FLAGS := $(COMMON_FLAGS) -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer

ENGINE_SRCS := src/order_book.cpp src/fast_order_book.cpp

.PHONY: all test ubsan sanitize bench clean

all: build/lob_app build/lob_tests build/lob_bench

build:
	mkdir -p build

build/lob_app: src/main.cpp $(ENGINE_SRCS) | build
	$(CXX) $(RELEASE_FLAGS) src/main.cpp $(ENGINE_SRCS) -pthread -o $@

build/lob_tests: tests/test_main.cpp $(ENGINE_SRCS) | build
	$(CXX) $(RELEASE_FLAGS) tests/test_main.cpp $(ENGINE_SRCS) -pthread -o $@

build/lob_tests_ubsan: tests/test_main.cpp $(ENGINE_SRCS) | build
	$(CXX) $(UBSAN_FLAGS) tests/test_main.cpp $(ENGINE_SRCS) -pthread -o $@

build/lob_tests_asan: tests/test_main.cpp $(ENGINE_SRCS) | build
	$(CXX) $(SANITIZE_FLAGS) tests/test_main.cpp $(ENGINE_SRCS) -pthread -o $@

build/lob_bench: benchmarks/benchmark_main.cpp $(ENGINE_SRCS) | build
	$(CXX) $(RELEASE_FLAGS) benchmarks/benchmark_main.cpp $(ENGINE_SRCS) -pthread -o $@

test: build/lob_tests
	./build/lob_tests

ubsan: build/lob_tests_ubsan
	./build/lob_tests_ubsan

sanitize: build/lob_tests_asan
	./build/lob_tests_asan

bench: build/lob_bench
	./build/lob_bench

clean:
	rm -rf build lob_app
