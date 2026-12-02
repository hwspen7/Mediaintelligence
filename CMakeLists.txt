cmake_minimum_required(VERSION 3.24)
project(MediaIntelligence LANGUAGES CXX)

include(CTest)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
find_package(Threads REQUIRED)

add_library(media_core STATIC
  core/src/inventory.cpp
  core/src/file_reader.cpp
  core/src/duplicates.cpp
  core/src/rename_plan.cpp
  core/src/parallel.cpp
  core/src/transaction.cpp
  core/src/path_policy.cpp
  core/src/fingerprint_cache.cpp
  core/src/resource_budget.cpp
  core/src/recovery_catalog.cpp
  core/src/io_scheduler.cpp
  core/src/mutation_gate.cpp
  core/src/directory_watcher.cpp
  core/src/journal_protection.cpp
  core/src/media_probe.cpp
  core/src/feature_vector.cpp
  core/src/integrity.cpp
  core/src/task_lifecycle.cpp
  core/src/platform_resources.cpp
  core/src/linux_storage.cpp
  core/src/private_workspace.cpp
  core/src/worker_containment.cpp
  core/src/worker_budget.cpp
  core/src/model_manifest.cpp
  core/src/workspace_index.cpp
  core/src/bmp_decode.cpp
  core/src/bmp_worker_ipc.cpp
  core/src/visual_features.cpp
  core/src/image_preprocess.cpp
  core/src/video_intelligence.cpp
  core/src/image_intelligence.cpp
)
target_include_directories(media_core PUBLIC include)
target_link_libraries(media_core PRIVATE Threads::Threads)
if(WIN32)
  target_compile_definitions(media_core PRIVATE _WIN32_WINNT=0x0A00 WINVER=0x0A00)
  target_link_libraries(media_core PRIVATE bcrypt winsqlite3 crypt32 advapi32 userenv ole32)
else()
  find_package(OpenSSL 3.0 REQUIRED COMPONENTS Crypto)
  find_package(SQLite3 REQUIRED)
  if(TARGET SQLite3::SQLite3)
    target_link_libraries(media_core PRIVATE OpenSSL::Crypto SQLite3::SQLite3)
  else()
    target_link_libraries(media_core PRIVATE OpenSSL::Crypto SQLite::SQLite3)
  endif()
endif()

function(media_warnings target)
  if(MSVC)
    target_compile_options(${target} PRIVATE /W4 /WX /permissive- /utf-8)
  else()
    target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic -Werror)
  endif()
endfunction()
media_warnings(media_core)

add_executable(media_cli app/cli/main.cpp)
target_link_libraries(media_cli PRIVATE media_core)
media_warnings(media_cli)
if(NOT BUILD_TESTING)
  add_executable(media_release_boundary tests/native/release_boundary.cpp)
  target_link_libraries(media_release_boundary PRIVATE media_core)
  media_warnings(media_release_boundary)
endif()

if(WIN32)
  # Explicit, separate trusted-user mutation surface. media_cli remains read-only.
  add_executable(media_archive_review app/cli/archive_review.cpp)
  target_link_libraries(media_archive_review PRIVATE media_core)
  media_warnings(media_archive_review)
  add_executable(media_bmp_worker app/worker/bmp_main.cpp app/worker/image_decode.cpp core/src/bmp_decode.cpp)
  target_compile_definitions(media_bmp_worker PRIVATE _WIN32_WINNT=0x0A00 WINVER=0x0A00)
  target_include_directories(media_bmp_worker PRIVATE include)
  target_link_libraries(media_bmp_worker PRIVATE advapi32 ole32 windowscodecs)
  if(MSVC)
    set_property(TARGET media_bmp_worker PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    # These workers use only inherited mapping/event handles, never a console.
    target_link_options(media_bmp_worker PRIVATE /SUBSYSTEM:WINDOWS /ENTRY:mainCRTStartup)
  endif()
  media_warnings(media_bmp_worker)
  add_executable(media_video_worker app/worker/bmp_main.cpp app/worker/video_decode.cpp app/worker/audio_decode.cpp)
  target_compile_definitions(media_video_worker PRIVATE MEDIA_VIDEO_WORKER _WIN32_WINNT=0x0A00 WINVER=0x0A00)
  target_include_directories(media_video_worker PRIVATE include)
  target_link_libraries(media_video_worker PRIVATE advapi32 ole32 mfplat mfreadwrite mfuuid)
  if(MSVC)
    set_property(TARGET media_video_worker PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    target_link_options(media_video_worker PRIVATE /SUBSYSTEM:WINDOWS /ENTRY:mainCRTStartup)
  endif()
  media_warnings(media_video_worker)
endif()
if(BUILD_TESTING)
  target_compile_definitions(media_core PRIVATE MEDIA_ENABLE_FAULT_FIXTURES MEDIA_ENABLE_INTERNAL_MUTATION)
  add_executable(media_bmp_decode_tests tests/native/bmp_decode_tests.cpp)
  target_link_libraries(media_bmp_decode_tests PRIVATE media_core)
  media_warnings(media_bmp_decode_tests)
  if(WIN32)
    add_executable(media_abnormal_bmp_worker tests/native/abnormal_bmp_worker.cpp)
    target_include_directories(media_abnormal_bmp_worker PRIVATE include)
    target_link_libraries(media_abnormal_bmp_worker PRIVATE ws2_32)
    if(MSVC)
      set_property(TARGET media_abnormal_bmp_worker PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
      target_link_options(media_abnormal_bmp_worker PRIVATE /SUBSYSTEM:WINDOWS /ENTRY:mainCRTStartup)
    endif()
    media_warnings(media_abnormal_bmp_worker)
    add_dependencies(media_bmp_decode_tests media_bmp_worker media_abnormal_bmp_worker)
    add_executable(media_decoder_isolation_tests tests/native/decoder_isolation_tests.cpp)
    target_link_libraries(media_decoder_isolation_tests PRIVATE media_core ws2_32)
    media_warnings(media_decoder_isolation_tests)
    add_dependencies(media_decoder_isolation_tests media_bmp_worker media_abnormal_bmp_worker)
    add_test(NAME decoder_isolation COMMAND media_decoder_isolation_tests $<TARGET_FILE:media_bmp_worker> $<TARGET_FILE:media_abnormal_bmp_worker>)
    set_tests_properties(decoder_isolation PROPERTIES TIMEOUT 300 RUN_SERIAL TRUE)
    add_executable(media_video_runtime_tests tests/native/video_runtime_tests.cpp)
    target_link_libraries(media_video_runtime_tests PRIVATE media_core)
    media_warnings(media_video_runtime_tests)
    add_dependencies(media_video_runtime_tests media_video_worker)
    add_test(NAME bmp_decode COMMAND media_bmp_decode_tests $<TARGET_FILE:media_bmp_worker> $<TARGET_FILE:media_abnormal_bmp_worker>)
  else()
    add_test(NAME bmp_decode COMMAND media_bmp_decode_tests)
  endif()
  set_tests_properties(bmp_decode PROPERTIES TIMEOUT 90)
  if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    add_executable(media_sqlite_allocation_tests tests/native/sqlite_allocation_tests.cpp)
    target_link_libraries(media_sqlite_allocation_tests PRIVATE media_core)
    media_warnings(media_sqlite_allocation_tests)
    add_test(NAME sqlite_allocation COMMAND media_sqlite_allocation_tests)
    set_tests_properties(sqlite_allocation PROPERTIES TIMEOUT 180)
    add_executable(media_filesystem_capacity_tests tests/native/filesystem_capacity_tests.cpp)
    target_link_libraries(media_filesystem_capacity_tests PRIVATE media_core)
    media_warnings(media_filesystem_capacity_tests)
  endif()
  if(WIN32)
    add_executable(media_windows_capacity_tests tests/native/windows_capacity_tests.cpp)
    target_link_libraries(media_windows_capacity_tests PRIVATE media_core)
    media_warnings(media_windows_capacity_tests)
  endif()
  add_executable(media_schema_history_tests tests/native/schema_history_tests.cpp)
  target_link_libraries(media_schema_history_tests PRIVATE media_core)
  media_warnings(media_schema_history_tests)
  add_test(NAME schema_history COMMAND media_schema_history_tests "${CMAKE_CURRENT_SOURCE_DIR}/tests/schema")
  set_tests_properties(schema_history PROPERTIES TIMEOUT 90)
  foreach(test IN ITEMS inventory foundation stress transaction cache batch budget transfer index stream recovery_catalog scheduler process_gate watcher database_crash journal_protection media_probe intelligence_foundation platform_resources containment feature_search controlled_runtime model_manifest workspace_index metadata_audit feature_job external_duplicates pipeline_protocol physical_scheduler database_concurrency allocation_fault linux_storage visual_features image_preprocess video_intelligence review_grouping persistent_ann p1_algorithms)
    add_executable(media_${test}_tests tests/native/${test}_tests.cpp)
    target_link_libraries(media_${test}_tests PRIVATE media_core)
    target_compile_definitions(media_${test}_tests PRIVATE MEDIA_ENABLE_INTERNAL_MUTATION)
    media_warnings(media_${test}_tests)
    add_test(NAME ${test} COMMAND media_${test}_tests)
    set_tests_properties(${test} PROPERTIES TIMEOUT 90)
  endforeach()
endif()

option(MEDIA_BUILD_FUZZER "Build coverage-guided media parser fuzzer" OFF)
if(MEDIA_BUILD_FUZZER)
  if(NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang" OR WIN32)
    message(FATAL_ERROR "The fuzz target requires Clang on Linux")
  endif()
  target_compile_options(media_core PRIVATE -fsanitize=fuzzer-no-link,address,undefined -fno-omit-frame-pointer)
  target_link_options(media_core INTERFACE -fsanitize=fuzzer-no-link,address,undefined)
  add_executable(media_fuzz tests/native/media_fuzz.cpp)
  target_link_libraries(media_fuzz PRIVATE media_core)
  target_compile_options(media_fuzz PRIVATE -fsanitize=fuzzer,address,undefined -fno-omit-frame-pointer)
  target_link_options(media_fuzz PRIVATE -fsanitize=fuzzer,address,undefined)
endif()

add_executable(media_benchmark tests/native/media_benchmark.cpp)
target_link_libraries(media_benchmark PRIVATE media_core)
if(WIN32)
  target_link_libraries(media_benchmark PRIVATE psapi)
endif()
media_warnings(media_benchmark)
if(BUILD_TESTING)
  add_test(NAME benchmark_smoke COMMAND media_benchmark 512)
  add_test(NAME external_benchmark_smoke COMMAND media_benchmark --external 512)
  add_test(NAME large_media_benchmark_smoke COMMAND media_benchmark --external-media 8 2)
  set_tests_properties(large_media_benchmark_smoke PROPERTIES TIMEOUT 90)
  set_tests_properties(external_benchmark_smoke PROPERTIES TIMEOUT 90)
  set_tests_properties(benchmark_smoke PROPERTIES TIMEOUT 90)
endif()

# Direct configured dependencies, not a transitive runtime inventory.
if(WIN32)
  set(MEDIA_COMPONENTS "Windows CNG|OS managed\nWindows SQLite|OS managed\nWindows DPAPI|OS managed\nWindows Advapi32|OS managed\nWindows Psapi|OS managed\n")
else()
  set(MEDIA_COMPONENTS "OpenSSL Crypto|${OPENSSL_VERSION}\nSQLite|${SQLite3_VERSION}\n")
endif()
file(WRITE "${CMAKE_BINARY_DIR}/native-dependencies.txt"
  "Compiler|${CMAKE_CXX_COMPILER_ID} ${CMAKE_CXX_COMPILER_VERSION}\nCMake|${CMAKE_VERSION}\nThreads|OS managed\n${MEDIA_COMPONENTS}")

# Optional, explicitly provisioned CPU SDK. No downloads during CMake configure.
set(MEDIA_ONNX_ROOT "" CACHE PATH "Trusted ONNX Runtime CPU SDK root")
if(MEDIA_ONNX_ROOT)
  find_path(MEDIA_ONNX_INCLUDE onnxruntime_cxx_api.h PATHS "${MEDIA_ONNX_ROOT}/include" NO_DEFAULT_PATH REQUIRED)
  find_library(MEDIA_ONNX_LIBRARY NAMES onnxruntime PATHS "${MEDIA_ONNX_ROOT}/lib" NO_DEFAULT_PATH REQUIRED)
  add_library(media_onnx STATIC core/src/onnx_inference.cpp)
  target_include_directories(media_onnx PUBLIC include)
  target_include_directories(media_onnx SYSTEM PRIVATE "${MEDIA_ONNX_INCLUDE}")
  target_link_libraries(media_onnx PUBLIC media_core PRIVATE "${MEDIA_ONNX_LIBRARY}")
  media_warnings(media_onnx)
  add_executable(media_onnx_probe app/cli/onnx_probe.cpp)
  target_link_libraries(media_onnx_probe PRIVATE media_onnx)
  media_warnings(media_onnx_probe)
  if(WIN32)
    add_custom_command(TARGET media_onnx_probe POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different
      "${MEDIA_ONNX_ROOT}/lib/onnxruntime.dll" "$<TARGET_FILE_DIR:media_onnx_probe>")
    if(EXISTS "${MEDIA_ONNX_ROOT}/lib/onnxruntime_providers_shared.dll")
      add_custom_command(TARGET media_onnx_probe POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${MEDIA_ONNX_ROOT}/lib/onnxruntime_providers_shared.dll" "$<TARGET_FILE_DIR:media_onnx_probe>")
    endif()
  else()
    set_property(TARGET media_onnx_probe PROPERTY BUILD_RPATH "${MEDIA_ONNX_ROOT}/lib")
  endif()
endif()

# Optional header-only ANN library, provisioned by a pinned source checkout.
set(MEDIA_HNSW_ROOT "" CACHE PATH "Trusted HNSWlib source root")
if(MEDIA_HNSW_ROOT)
  find_path(MEDIA_HNSW_INCLUDE hnswlib/hnswlib.h PATHS "${MEDIA_HNSW_ROOT}" NO_DEFAULT_PATH REQUIRED)
  add_library(media_ann STATIC core/src/ann_index.cpp)
  target_include_directories(media_ann PUBLIC include)
  # Keep the pinned upstream checkout immutable. Initialize the local in
  # the unused replacement branch in a build-local copy; do not suppress C4701.
  set(MEDIA_HNSW_PATCHED "${CMAKE_BINARY_DIR}/hnsw-compat")
  file(MAKE_DIRECTORY "${MEDIA_HNSW_PATCHED}")
  file(COPY "${MEDIA_HNSW_INCLUDE}/hnswlib" DESTINATION "${MEDIA_HNSW_PATCHED}")
  set(MEDIA_HNSW_HEADER "${MEDIA_HNSW_PATCHED}/hnswlib/hnswalg.h")
  file(READ "${MEDIA_HNSW_INCLUDE}/hnswlib/hnswalg.h" MEDIA_HNSW_TEXT)
  string(REGEX MATCHALL "tableint internal_id_replaced" MEDIA_HNSW_MATCHES "${MEDIA_HNSW_TEXT}")
  list(LENGTH MEDIA_HNSW_MATCHES MEDIA_HNSW_MATCH_COUNT)
  string(FIND "${MEDIA_HNSW_TEXT}" "tableint internal_id_replaced;" MEDIA_HNSW_DECLARATION)
  if(NOT MEDIA_HNSW_MATCH_COUNT EQUAL 1 OR MEDIA_HNSW_DECLARATION LESS 0)
    message(FATAL_ERROR "Unexpected HNSW source: review compatibility patch")
  endif()
  string(REPLACE "tableint internal_id_replaced;" "tableint internal_id_replaced = 0;" MEDIA_HNSW_TEXT "${MEDIA_HNSW_TEXT}")
  file(WRITE "${MEDIA_HNSW_HEADER}" "${MEDIA_HNSW_TEXT}")
  target_include_directories(media_ann SYSTEM PRIVATE "${MEDIA_HNSW_PATCHED}")
  target_link_libraries(media_ann PUBLIC media_core Threads::Threads)
  # Disable optional SIMD selection in the portable acceptance build.
  target_compile_definitions(media_ann PRIVATE NO_MANUAL_VECTORIZATION)
  media_warnings(media_ann)
  if(BUILD_TESTING)
    add_executable(media_ann_tests tests/native/ann_index_tests.cpp)
    target_link_libraries(media_ann_tests PRIVATE media_ann)
    media_warnings(media_ann_tests)
    add_test(NAME ann_index COMMAND media_ann_tests)
    set_tests_properties(ann_index PROPERTIES TIMEOUT 120)
  endif()
endif()

if(BUILD_TESTING)
  add_executable(media_resident_soak tests/native/resident_soak.cpp)
  target_link_libraries(media_resident_soak PRIVATE media_core)
  if(WIN32)
    target_link_libraries(media_resident_soak PRIVATE psapi)
  endif()
  media_warnings(media_resident_soak)
  add_test(NAME resident_soak_smoke COMMAND media_resident_soak 128 2 4)
  set_tests_properties(resident_soak_smoke PROPERTIES TIMEOUT 90)
  # Bound ASan quarantine only in this instrumented smoke, not release RSS gates.
  if(CMAKE_CXX_FLAGS MATCHES "fsanitize=address")
    set_tests_properties(resident_soak_smoke PROPERTIES ENVIRONMENT
      "ASAN_OPTIONS=detect_leaks=1:halt_on_error=1:quarantine_size_mb=16:thread_local_quarantine_size_kb=64")
  endif()
endif()

# Bounded integrated library review requires both explicitly provisioned
# CPU dependencies. The default build remains independent of them.
if(WIN32 AND TARGET media_onnx AND TARGET media_ann)
  add_executable(media_library_review app/cli/library_review.cpp)
  target_link_libraries(media_library_review PRIVATE media_onnx media_ann)
  media_warnings(media_library_review)
  add_dependencies(media_library_review media_bmp_worker media_video_worker)
  add_custom_command(TARGET media_library_review POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different
    "${MEDIA_ONNX_ROOT}/lib/onnxruntime.dll" "$<TARGET_FILE_DIR:media_library_review>")
  if(EXISTS "${MEDIA_ONNX_ROOT}/lib/onnxruntime_providers_shared.dll")
    add_custom_command(TARGET media_library_review POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different
      "${MEDIA_ONNX_ROOT}/lib/onnxruntime_providers_shared.dll" "$<TARGET_FILE_DIR:media_library_review>")
  endif()
endif()

# Optional desktop shell; Qt is explicitly provisioned by the operator.
option(MEDIA_BUILD_QT "Build Windows Qt desktop review application" OFF)
if(MEDIA_BUILD_QT)
  if(NOT WIN32 OR NOT TARGET media_library_review)
    message(FATAL_ERROR "Desktop review requires Windows and native ONNX/HNSW targets")
  endif()
  find_package(Qt6 6.5 REQUIRED COMPONENTS Widgets Sql OPTIONAL_COMPONENTS Multimedia)
  qt_add_executable(media_desktop WIN32 app/gui/main.cpp)
  target_link_libraries(media_desktop PRIVATE Qt6::Widgets Qt6::Sql)
  if(TARGET Qt6::Multimedia)
    target_link_libraries(media_desktop PRIVATE Qt6::Multimedia)
    target_compile_definitions(media_desktop PRIVATE MEDIA_AUDIO_PLAYBACK=1)
  endif()
  media_warnings(media_desktop)
  add_dependencies(media_desktop media_cli media_library_review media_archive_review)
  if(BUILD_TESTING)
    add_test(NAME desktop_smoke COMMAND media_desktop --smoke)
    add_test(NAME desktop_review_self_test COMMAND media_desktop --self-test)
    set_tests_properties(desktop_smoke desktop_review_self_test PROPERTIES TIMEOUT 60 ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
  endif()
endif()

# Coordinate tests sharing the Windows native mutation gate.
if(BUILD_TESTING AND WIN32)
  set_tests_properties(
    transaction
    batch
    transfer
    recovery_catalog
    process_gate
    PROPERTIES RESOURCE_LOCK media_native_mutation
  )
endif()
