# One-command wrapper over CMake presets.
# Requires: cmake, ninja   (brew install cmake ninja)
#
#   make            configure + build (release)
#   make test       build + run the test suite (ctest)
#   make debug      build + test with the debug preset
#   make asan       build + test with AddressSanitizer + UBSan
#   make clean      remove the build tree

.PHONY: all configure build test bench sweep pipeline-bench sim net-demo net-demo-paced print_logs debug asan clean

# Tag for the benchmark results CSV, e.g.  make bench LABEL=soa-orderbook
LABEL ?= run

all: build

configure:
	cmake --preset release

build: configure
	cmake --build --preset release

test: build
	ctest --preset release

bench: build
	./build/release/benchmarks/latency_bench --label "$(LABEL)"

sweep: build
	./build/release/benchmarks/rival_sweep --label "$(LABEL)"

pipeline-bench: build
	./build/release/benchmarks/pipeline_bench

sim: build
	./build/release/deterministic_sim/app/deterministic_sim

net-demo: build
	bash scripts/run_net_demo.sh build/release 20000

net-demo-paced: build
	bash scripts/run_net_demo.sh build/release 1000000 1

debug:
	cmake --preset debug
	cmake --build --preset debug
	ctest --preset debug

asan:
	cmake --preset asan
	cmake --build --preset asan
	ctest --preset asan

print_logs: build
	./build/release/trading_system/app/journal_reader

clean:
	rm -rf build
