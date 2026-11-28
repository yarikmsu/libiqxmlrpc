#!/bin/bash -eu
# ClusterFuzzLite build script for libiqxmlrpc.
#
# Runs inside the image built from .clusterfuzzlite/Dockerfile. The base image
# provides CC, CXX, CFLAGS, CXXFLAGS, LIB_FUZZING_ENGINE, SRC, WORK and OUT.
#
# Local run (from the repository root; fuzz/README.md also shows how to run a
# fuzzer). compile needs FUZZING_LANGUAGE, which the image does not set.
#   docker build -t libiqxmlrpc-cflite -f .clusterfuzzlite/Dockerfile .
#   mkdir -p out
#   docker run --rm -e SANITIZER=address -e FUZZING_LANGUAGE=c++ \
#       -v "$PWD/out:/out" libiqxmlrpc-cflite compile

# libxml2: static and instrumented with the same sanitizer as the library.
cmake -S "$SRC/libxml2" -B "$WORK/libxml2-build" \
    -DCMAKE_C_COMPILER="$CC" \
    -DCMAKE_C_FLAGS="$CFLAGS" \
    -DCMAKE_INSTALL_PREFIX="$WORK/deps" \
    -DBUILD_SHARED_LIBS=OFF \
    -DLIBXML2_WITH_ICU=OFF \
    -DLIBXML2_WITH_ZLIB=OFF \
    -DLIBXML2_WITH_PYTHON=OFF \
    -DLIBXML2_WITH_PROGRAMS=OFF \
    -DLIBXML2_WITH_TESTS=OFF
cmake --build "$WORK/libxml2-build" -j"$(nproc)"
cmake --install "$WORK/libxml2-build"

# libiqxmlrpc and its fuzz targets, using the project's own CMake rules
# (fuzz/CMakeLists.txt), so local, CI and ClusterFuzzLite builds stay the same.
# ENABLE_WERROR=OFF: the base image's clang is not pinned and moves often, and
# a new warning must not stop fuzzing. The regular CI builds still use -Werror.
cmake -S "$SRC/libiqxmlrpc" -B "$WORK/build" \
    -DCMAKE_C_COMPILER="$CC" \
    -DCMAKE_CXX_COMPILER="$CXX" \
    -DCMAKE_C_FLAGS="$CFLAGS" \
    -DCMAKE_CXX_FLAGS="$CXXFLAGS" \
    -DENABLE_WERROR=OFF \
    -DBUILD_SHARED_LIBS=OFF \
    -DOPENSSL_USE_STATIC_LIBS=TRUE \
    -DLIBXML2_INCLUDE_DIR="$WORK/deps/include/libxml2" \
    -DLIBXML2_LIBRARY="$WORK/deps/lib/libxml2.a" \
    -Dbuild_tests=OFF \
    -Dbuild_docs=OFF \
    -Dbuild_fuzzers=ON \
    -DLIB_FUZZING_ENGINE="$LIB_FUZZING_ENGINE"
cmake --build "$WORK/build" --target fuzzers -j"$(nproc)"

cd "$SRC/libiqxmlrpc"
shopt -s nullglob  # an empty or missing corpus directory gives no seeds
# The targets CMake built: fuzz/CMakeLists.txt writes its FUZZ_TARGETS list
# to fuzz_targets.txt, so this script needs no list of its own.
mapfile -t targets < "$WORK/build/fuzz/fuzz_targets.txt"
for name in "${targets[@]}"; do
    cp "$WORK/build/fuzz/$name" "$OUT/"

    # Dictionaries are generated as <fuzzer>.dict by fuzz/CMakeLists.txt.
    if [ -f "$WORK/build/fuzz/$name.dict" ]; then
        cp "$WORK/build/fuzz/$name.dict" "$OUT/"
    fi

    # Seed corpus: fuzz/corpus/<name without "fuzz_">/. Removed first so a
    # reused $OUT does not keep seeds that were deleted from the repository.
    seed_zip="$OUT/${name}_seed_corpus.zip"
    rm -f "$seed_zip"
    seeds=(fuzz/corpus/"${name#fuzz_}"/*)
    if [ ${#seeds[@]} -gt 0 ]; then
        zip -j -q "$seed_zip" "${seeds[@]}"
    fi
done
