# One-command wrapper over CMake presets.
# Requires: cmake, ninja   (brew install cmake ninja)
#
#   make            configure + build (release)
#   make test       build + run the test suite (ctest)
#   make debug      build + test with the debug preset
#   make asan       build + test with AddressSanitizer + UBSan
#   make clean      remove the build tree

.PHONY: all configure build test bench sim debug asan clean

all: build

configure:
	cmake --preset release

build: configure
	cmake --build --preset release

test: build
	ctest --preset release

bench: build
	./build/release/benchmarks/latency_bench

sim: build
	./build/release/deterministic_sim/app/deterministic_sim

debug:
	cmake --preset debug
	cmake --build --preset debug
	ctest --preset debug

asan:
	cmake --preset asan
	cmake --build --preset asan
	ctest --preset asan

clean:
	rm -rf build
