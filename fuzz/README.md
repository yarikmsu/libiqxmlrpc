# Fuzz Testing for libiqxmlrpc

This directory contains fuzz targets for testing libiqxmlrpc with various fuzzing engines.

## Fuzz Targets

- **fuzz_request**: XML-RPC request parsing (`parse_request`)
- **fuzz_response**: XML-RPC response parsing (`parse_response`)
- **fuzz_value**: XML-RPC `Value` type handling
- **fuzz_serialize**: serialization round trips
- **fuzz_dispatcher**: method dispatcher and introspection
- **fuzz_http**: HTTP header parsing
- **fuzz_packet**: HTTP packet streaming parser
- **fuzz_xheaders**: `XHeaders` container operations
- **fuzz_inet_addr**: `Inet_addr` hostname / IP parsing
- **fuzz_num_conv**: number conversion functions
- **fuzz_base64**: base64 decoding

Seed inputs live in `corpus/<target name without fuzz_>/`, and the `*.dict`
files hold tokens for the XML, HTTP, address and dispatcher targets.

## Running Locally

### Prerequisites

- Clang with libFuzzer support (on Linux) or Homebrew LLVM (on macOS)
- Boost libraries
- libxml2
- OpenSSL
- CMake 3.21+ (for presets)

### Quick Start with CMake Presets (Recommended)

The easiest way to build fuzzers is using CMake presets:

```bash
# Linux
cmake --preset fuzzing
cmake --build --preset fuzzing

# macOS (Apple Silicon) - requires: brew install llvm
cmake --preset fuzzing-macos
cmake --build --preset fuzzing-macos

# macOS (Intel) - requires: brew install llvm
cmake --preset fuzzing-macos-intel
cmake --build --preset fuzzing-macos-intel

# Run a fuzzer
mkdir -p corpus/request
./build-fuzz/fuzz/fuzz_request corpus/request/
```

List available presets with:
```bash
cmake --list-presets
```

### Quick Test with Test Harness

You can verify the fuzz targets work without libFuzzer using the test harness:

```bash
# Build the library first
mkdir build && cd build
cmake .. -DCMAKE_CXX_FLAGS="-DBOOST_TIMER_ENABLE_DEPRECATED"
make -j$(nproc)
cd ..

# Compile a fuzz target with test harness
clang++ -std=c++17 -DBOOST_TIMER_ENABLE_DEPRECATED \
    -I. \
    fuzz/fuzz_request.cc fuzz/test_harness.cc \
    -o test_fuzz_request \
    -Lbuild/libiqxmlrpc -liqxmlrpc \
    -lxml2 -lpthread

# Test with sample input
echo '<?xml version="1.0"?><methodCall><methodName>test</methodName></methodCall>' | \
    LD_LIBRARY_PATH=build/libiqxmlrpc ./test_fuzz_request
```

### Build with libFuzzer (Linux)

```bash
mkdir build-fuzz && cd build-fuzz
cmake .. \
    -DCMAKE_C_COMPILER=clang \
    -DCMAKE_CXX_COMPILER=clang++ \
    -DCMAKE_CXX_FLAGS="-fsanitize=fuzzer-no-link,address,undefined -fno-sanitize-recover=undefined -DBOOST_TIMER_ENABLE_DEPRECATED" \
    -DLIB_FUZZING_ENGINE="-fsanitize=fuzzer" \
    -Dbuild_fuzzers=ON

make -j$(nproc) fuzzers

# Run a fuzzer
./fuzz/fuzz_request corpus_dir/
```

### Build with libFuzzer (macOS with Homebrew LLVM)

```bash
brew install llvm

mkdir build-fuzz && cd build-fuzz
cmake .. \
    -DCMAKE_C_COMPILER=/opt/homebrew/opt/llvm/bin/clang \
    -DCMAKE_CXX_COMPILER=/opt/homebrew/opt/llvm/bin/clang++ \
    -DCMAKE_CXX_FLAGS="-fsanitize=fuzzer-no-link,address,undefined -fno-sanitize-recover=undefined -DBOOST_TIMER_ENABLE_DEPRECATED" \
    -DLIB_FUZZING_ENGINE="-fsanitize=fuzzer" \
    -Dbuild_fuzzers=ON

make -j$(nproc) fuzzers
```

### Creating a Seed Corpus

Create a directory with sample XML-RPC messages:

```bash
mkdir corpus_request
echo '<?xml version="1.0"?><methodCall><methodName>test</methodName></methodCall>' > corpus_request/sample1.xml
./fuzz/fuzz_request corpus_request/
```

## Continuous Fuzzing (ClusterFuzzLite)

All fuzz targets run under [ClusterFuzzLite](https://google.github.io/clusterfuzzlite/)
in GitHub Actions. The build lives in `.clusterfuzzlite/` (`Dockerfile`,
`build.sh`, `project.yaml`) and uses this directory's CMake rules, corpora and
dictionaries.

| Workflow | When | What |
|----------|------|------|
| `cflite_pr.yml` | Every PR | 5 min of fuzzing with ASan and UBSan; fails on new crashes |
| `cflite_build.yml` | Push to master | Builds master so PR fuzzing ignores crashes master already has |
| `cflite_batch.yml` | Daily | 1 h each with ASan, UBSan and MSan, one sanitizer per run; grows the corpus |
| `cflite_cron.yml` | Daily | Corpus pruning and a coverage report |

Crash inputs, corpora and coverage reports are uploaded as workflow artifacts.
ClusterFuzzLite names corpus and crash artifacts after the fuzz target only
(`cifuzz-corpus-<target>`, `crashes-<target>`), and a name can be used once
per workflow run. So batch fuzzing runs each sanitizer in its own workflow
run, and PR fuzzing also uploads its crash inputs as
`pr-crashes-<sanitizer>`. Batch fuzzing and corpus pruning both replace the
corpus, so they share a concurrency group: one waits while the other runs.

To reproduce the ClusterFuzzLite build locally (needs Docker):

```bash
docker build -t libiqxmlrpc-cflite -f .clusterfuzzlite/Dockerfile .
mkdir -p out
docker run --rm -e SANITIZER=address -e FUZZING_LANGUAGE=c++ \
    -v "$PWD/out:/out" libiqxmlrpc-cflite compile

# Run a fuzzer with its seed corpus and dictionary
docker run --rm -e SANITIZER=address -e FUZZING_LANGUAGE=c++ \
    -e RUN_FUZZER_MODE=interactive -e HELPER=True \
    -v "$PWD/out:/out" gcr.io/oss-fuzz-base/base-runner \
    run_fuzzer fuzz_request -max_total_time=60
```
