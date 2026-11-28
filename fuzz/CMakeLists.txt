cmake_minimum_required(VERSION 3.10)

# Fuzz targets for libiqxmlrpc
#
# Build requirements:
#   - LIB_FUZZING_ENGINE must be set (e.g., -fsanitize=fuzzer for libFuzzer)
#   - Recommend building with ASan/UBSan for maximum bug detection:
#     cmake -DCMAKE_CXX_FLAGS="-fsanitize=fuzzer-no-link,address,undefined -fno-sanitize-recover=undefined" \
#           -DLIB_FUZZING_ENGINE="-fsanitize=fuzzer" ..
#     (-fno-sanitize-recover=undefined makes a UBSan error stop the fuzzer
#     and save the input; otherwise it is only printed.)
#
# Running fuzzers:
#   ./fuzz_request -dict=../fuzz/xml.dict corpus/request/
#   ./fuzz_response -dict=../fuzz/xml.dict corpus/response/
#   ./fuzz_http -dict=../fuzz/http.dict corpus/http/
#   ./fuzz_value -dict=../fuzz/xml.dict corpus/value/
#   ./fuzz_packet -dict=../fuzz/http.dict corpus/packet/
#   ./fuzz_base64 corpus/base64/
#   ./fuzz_serialize -dict=../fuzz/xml.dict corpus/serialize/
#   ./fuzz_num_conv corpus/num_conv/
#   ./fuzz_xheaders corpus/xheaders/
#   ./fuzz_inet_addr -dict=../fuzz/inet_addr.dict corpus/inet_addr/
#   ./fuzz_dispatcher -dict=../fuzz/dispatcher.dict corpus/dispatcher/
#
# Dictionaries:
#   xml.dict        - XML-RPC tokens for fuzz_request, fuzz_response, fuzz_value, fuzz_serialize
#   http.dict       - HTTP tokens for fuzz_http, fuzz_packet
#   inet_addr.dict  - IP/hostname tokens for fuzz_inet_addr
#   dispatcher.dict - Method dispatch tokens for fuzz_dispatcher
#
# Seed corpus:
#   fuzz/corpus/ contains initial seed inputs for each fuzzer

# Validate that LIB_FUZZING_ENGINE is set
if(NOT DEFINED LIB_FUZZING_ENGINE OR "${LIB_FUZZING_ENGINE}" STREQUAL "")
  message(WARNING "LIB_FUZZING_ENGINE not set. Fuzz targets will not link correctly. "
                  "Set -DLIB_FUZZING_ENGINE=\"-fsanitize=fuzzer\" for libFuzzer.")
endif()

set(FUZZ_TARGETS
  fuzz_request
  fuzz_response
  fuzz_http
  fuzz_value
  fuzz_packet
  fuzz_base64
  fuzz_serialize
  fuzz_num_conv
  fuzz_xheaders
  fuzz_inet_addr
  fuzz_dispatcher
)

foreach(target ${FUZZ_TARGETS})
  # EXCLUDE_FROM_ALL prevents building fuzz targets in normal builds
  # Build explicitly with: cmake --build <dir> --target fuzzers
  # (or a single one, e.g. --target fuzz_request)
  add_executable(${target} EXCLUDE_FROM_ALL ${target}.cc)
  target_link_libraries(${target} iqxmlrpc ${LIB_FUZZING_ENGINE})
  target_include_directories(${target} PRIVATE ${CMAKE_SOURCE_DIR})
endforeach()

add_custom_target(fuzzers)
add_dependencies(fuzzers ${FUZZ_TARGETS})

# FUZZ_TARGETS, one per line, for .clusterfuzzlite/build.sh and the CI fuzz
# job, so neither keeps its own copy of the list
string(REPLACE ";" "\n" FUZZ_TARGETS_LINES "${FUZZ_TARGETS}")
file(WRITE ${CMAKE_CURRENT_BINARY_DIR}/fuzz_targets.txt "${FUZZ_TARGETS_LINES}\n")

# Copy dictionaries as <fuzzer_name>.dict, the libFuzzer/ClusterFuzzLite
# convention; .clusterfuzzlite/build.sh ships them next to each binary
configure_file(${CMAKE_CURRENT_SOURCE_DIR}/xml.dict
               ${CMAKE_CURRENT_BINARY_DIR}/fuzz_request.dict COPYONLY)
configure_file(${CMAKE_CURRENT_SOURCE_DIR}/xml.dict
               ${CMAKE_CURRENT_BINARY_DIR}/fuzz_response.dict COPYONLY)
configure_file(${CMAKE_CURRENT_SOURCE_DIR}/xml.dict
               ${CMAKE_CURRENT_BINARY_DIR}/fuzz_value.dict COPYONLY)
configure_file(${CMAKE_CURRENT_SOURCE_DIR}/xml.dict
               ${CMAKE_CURRENT_BINARY_DIR}/fuzz_serialize.dict COPYONLY)
configure_file(${CMAKE_CURRENT_SOURCE_DIR}/http.dict
               ${CMAKE_CURRENT_BINARY_DIR}/fuzz_http.dict COPYONLY)
configure_file(${CMAKE_CURRENT_SOURCE_DIR}/http.dict
               ${CMAKE_CURRENT_BINARY_DIR}/fuzz_packet.dict COPYONLY)
configure_file(${CMAKE_CURRENT_SOURCE_DIR}/inet_addr.dict
               ${CMAKE_CURRENT_BINARY_DIR}/fuzz_inet_addr.dict COPYONLY)
configure_file(${CMAKE_CURRENT_SOURCE_DIR}/dispatcher.dict
               ${CMAKE_CURRENT_BINARY_DIR}/fuzz_dispatcher.dict COPYONLY)

# Copy seed corpus directories for local testing
# ClusterFuzzLite uses <fuzzer_name>_seed_corpus.zip files that
# .clusterfuzzlite/build.sh creates from the same directories
file(GLOB CORPUS_DIRS "${CMAKE_CURRENT_SOURCE_DIR}/corpus/*")
foreach(corpus_dir ${CORPUS_DIRS})
  get_filename_component(corpus_name ${corpus_dir} NAME)
  file(COPY ${corpus_dir} DESTINATION ${CMAKE_CURRENT_BINARY_DIR}/corpus/)
endforeach()
