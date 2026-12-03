cmake_minimum_required(VERSION 3.24)
project(MediaIntelligence LANGUAGES CXX)

include(CTest)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
find_package(Threads REQUIRED)

add_library(media_core STATIC
  compute/storage_engine/inventory.cpp
  compute/storage_engine/file_reader.cpp
  compute/similarity_search/duplicates.cpp
  compute/file_transactions/rename_plan.cpp
  compute/execution_runtime/parallel.cpp
  compute/file_transactions/transaction.cpp
  compute/system_security/path_policy.cpp
  compute/similarity_search/fingerprint_cache.cpp
  compute/execution_runtime/resource_budget.cpp
  compute/file_transactions/recovery_catalog.cpp
  compute/execution_runtime/io_scheduler.cpp
  compute/system_security/mutation_gate.cpp
  compute/storage_engine/directory_watcher.cpp
  compute/system_security/journal_protection.cpp
  compute/storage_engine/media_probe.cpp
  compute/similarity_search/feature_vector.cpp
  compute/system_security/integrity.cpp
  compute/execution_runtime/task_lifecycle.cpp
  compute/execution_runtime/platform_resources.cpp
  compute/storage_engine/linux_storage.cpp
  compute/system_security/private_workspace.cpp
  compute/system_security/worker_containment.cpp
  compute/execution_runtime/worker_budget.cpp
  compute/model_inference/model_manifest.cpp
  compute/similarity_search/workspace_index.cpp
  compute/image_processing/bmp_decode.cpp
  compute/image_processing/bmp_worker_ipc.cpp
  compute/image_processing/visual_features.cpp
  compute/image_processing/image_preprocess.cpp
  compute/video_processing/video_intelligence.cpp
  compute/image_processing/image_intelligence.cpp
)
target_include_directories(media_core PUBLIC interfaces)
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

add_executable(media_cli applications/command_line/main.cpp)
target_link_libraries(media_cli PRIVATE media_core)
media_warnings(media_cli)
if(NOT BUILD_TESTING)
  add_executable(media_release_boundary tests/system_security/release_boundary.cpp)
  target_link_libraries(media_release_boundary PRIVATE media_core)
  media_warnings(media_release_boundary)
endif()

if(WIN32)
  # Explicit, separate trusted-user mutation surface. media_cli remains read-only.
  add_executable(media_archive_review applications/command_line/archive_review.cpp)
  target_link_libraries(media_archive_review PRIVATE media_core)
  media_warnings(media_archive_review)
  add_executable(media_bmp_worker applications/media_workers/bmp_main.cpp applications/media_workers/image_decode.cpp compute/image_processing/bmp_decode.cpp)
  target_compile_definitions(media_bmp_worker PRIVATE _WIN32_WINNT=0x0A00 WINVER=0x0A00)
  target_include_directories(media_bmp_worker PRIVATE interfaces)
  target_link_libraries(media_bmp_worker PRIVATE advapi32 ole32 windowscodecs)
  if(MSVC)
    set_property(TARGET media_bmp_worker PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    # These workers use only inherited mapping/event handles, never a console.
    target_link_options(media_bmp_worker PRIVATE /SUBSYSTEM:WINDOWS /ENTRY:mainCRTStartup)
  endif()
  media_warnings(media_bmp_worker)
  add_executable(media_video_worker applications/media_workers/bmp_main.cpp applications/media_workers/video_decode.cpp applications/media_workers/audio_decode.cpp)
  target_compile_definitions(media_video_worker PRIVATE MEDIA_VIDEO_WORKER _WIN32_WINNT=0x0A00 WINVER=0x0A00)
  target_include_directories(media_video_worker PRIVATE interfaces)
  target_link_libraries(media_video_worker PRIVATE advapi32 ole32 mfplat mfreadwrite mfuuid)
  if(MSVC)
    set_property(TARGET media_video_worker PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    target_link_options(media_video_worker PRIVATE /SUBSYSTEM:WINDOWS /ENTRY:mainCRTStartup)
  endif()
  media_warnings(media_video_worker)
endif()
if(BUILD_TESTING)
  target_compile_definitions(media_core PRIVATE MEDIA_ENABLE_FAULT_FIXTURES MEDIA_ENABLE_INTERNAL_MUTATION)
  add_executable(media_bmp_decode_tests tests/image_processing/bmp_decode_tests.cpp)
  target_link_libraries(media_bmp_decode_tests PRIVATE media_core)
  media_warnings(media_bmp_decode_tests)
  if(WIN32)
    add_executable(media_abnormal_bmp_worker tests/image_processing/abnormal_bmp_worker.cpp)
    target_include_directories(media_abnormal_bmp_worker PRIVATE interfaces)
    target_link_libraries(media_abnormal_bmp_worker PRIVATE ws2_32)
    if(MSVC)
      set_property(TARGET media_abnormal_bmp_worker PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
      target_link_options(media_abnormal_bmp_worker PRIVATE /SUBSYSTEM:WINDOWS /ENTRY:mainCRTStartup)
    endif()
    media_warnings(media_abnormal_bmp_worker)
    add_dependencies(media_bmp_decode_tests media_bmp_worker media_abnormal_bmp_worker)
    add_executable(media_decoder_isolation_tests tests/system_security/decoder_isolation_tests.cpp)
    target_link_libraries(media_decoder_isolation_tests PRIVATE media_core ws2_32)
    media_warnings(media_decoder_isolation_tests)
    add_dependencies(media_decoder_isolation_tests media_bmp_worker media_abnormal_bmp_worker)
    add_test(NAME decoder_isolation COMMAND media_decoder_isolation_tests $<TARGET_FILE:media_bmp_worker> $<TARGET_FILE:media_abnormal_bmp_worker>)
    set_tests_properties(decoder_isolation PROPERTIES TIMEOUT 300 RUN_SERIAL TRUE)
    add_executable(media_video_runtime_tests tests/video_processing/video_runtime_tests.cpp)
    target_link_libraries(media_video_runtime_tests PRIVATE media_core)
    media_warnings(media_video_runtime_tests)
    add_dependencies(media_video_runtime_tests media_video_worker)
    add_test(NAME bmp_decode COMMAND media_bmp_decode_tests $<TARGET_FILE:media_bmp_worker> $<TARGET_FILE:media_abnormal_bmp_worker>)
  else()
    add_test(NAME bmp_decode COMMAND media_bmp_decode_tests)
  endif()
  set_tests_properties(bmp_decode PROPERTIES TIMEOUT 90)
  if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    add_executable(media_sqlite_allocation_tests tests/storage_engine/sqlite_allocation_tests.cpp)
    target_link_libraries(media_sqlite_allocation_tests PRIVATE media_core)
    media_warnings(media_sqlite_allocation_tests)
    add_test(NAME sqlite_allocation COMMAND media_sqlite_allocation_tests)
    set_tests_properties(sqlite_allocation PROPERTIES TIMEOUT 180)
    add_executable(media_filesystem_capacity_tests tests/storage_engine/filesystem_capacity_tests.cpp)
    target_link_libraries(media_filesystem_capacity_tests PRIVATE media_core)
    media_warnings(media_filesystem_capacity_tests)
  endif()
  if(WIN32)
    add_executable(media_windows_capacity_tests tests/storage_engine/windows_capacity_tests.cpp)
    target_link_libraries(media_windows_capacity_tests PRIVATE media_core)
    media_warnings(media_windows_capacity_tests)
  endif()
  add_executable(media_schema_history_tests tests/storage_engine/schema_history_tests.cpp)
  target_link_libraries(media_schema_history_tests PRIVATE media_core)
  media_warnings(media_schema_history_tests)
  add_test(NAME schema_history COMMAND media_schema_history_tests "${CMAKE_CURRENT_SOURCE_DIR}/datasets/database_schemas")
  set_tests_properties(schema_history PROPERTIES TIMEOUT 90)
  set(media_test_source_allocation_fault tests/system_security/allocation_fault_tests.cpp)
  set(media_test_source_ann_index tests/similarity_search/ann_index_tests.cpp)
  set(media_test_source_batch tests/file_transactions/batch_tests.cpp)
  set(media_test_source_bmp_decode tests/image_processing/bmp_decode_tests.cpp)
  set(media_test_source_budget tests/execution_runtime/budget_tests.cpp)
  set(media_test_source_cache tests/similarity_search/cache_tests.cpp)
  set(media_test_source_containment tests/system_security/containment_tests.cpp)
  set(media_test_source_controlled_runtime tests/execution_runtime/controlled_runtime_tests.cpp)
  set(media_test_source_database_concurrency tests/storage_engine/database_concurrency_tests.cpp)
  set(media_test_source_database_crash tests/storage_engine/database_crash_tests.cpp)
  set(media_test_source_decoder_isolation tests/system_security/decoder_isolation_tests.cpp)
  set(media_test_source_external_duplicates tests/similarity_search/external_duplicates_tests.cpp)
  set(media_test_source_feature_job tests/similarity_search/feature_job_tests.cpp)
  set(media_test_source_feature_search tests/similarity_search/feature_search_tests.cpp)
  set(media_test_source_filesystem_capacity tests/storage_engine/filesystem_capacity_tests.cpp)
  set(media_test_source_foundation tests/integration/foundation_tests.cpp)
  set(media_test_source_image_preprocess tests/image_processing/image_preprocess_tests.cpp)
  set(media_test_source_index tests/similarity_search/index_tests.cpp)
  set(media_test_source_intelligence_foundation tests/integration/intelligence_foundation_tests.cpp)
  set(media_test_source_inventory tests/storage_engine/inventory_tests.cpp)
  set(media_test_source_journal_protection tests/system_security/journal_protection_tests.cpp)
  set(media_test_source_linux_storage tests/storage_engine/linux_storage_tests.cpp)
  set(media_test_source_media_probe tests/integration/media_probe_tests.cpp)
  set(media_test_source_metadata_audit tests/system_security/metadata_audit_tests.cpp)
  set(media_test_source_model_manifest tests/model_inference/model_manifest_tests.cpp)
  set(media_test_source_p1_algorithms tests/integration/p1_algorithms_tests.cpp)
  set(media_test_source_persistent_ann tests/similarity_search/persistent_ann_tests.cpp)
  set(media_test_source_physical_scheduler tests/execution_runtime/physical_scheduler_tests.cpp)
  set(media_test_source_pipeline_protocol tests/execution_runtime/pipeline_protocol_tests.cpp)
  set(media_test_source_platform_resources tests/execution_runtime/platform_resources_tests.cpp)
  set(media_test_source_process_gate tests/system_security/process_gate_tests.cpp)
  set(media_test_source_recovery_catalog tests/file_transactions/recovery_catalog_tests.cpp)
  set(media_test_source_review_grouping tests/similarity_search/review_grouping_tests.cpp)
  set(media_test_source_scheduler tests/execution_runtime/scheduler_tests.cpp)
  set(media_test_source_schema_history tests/storage_engine/schema_history_tests.cpp)
  set(media_test_source_sqlite_allocation tests/storage_engine/sqlite_allocation_tests.cpp)
  set(media_test_source_stream tests/execution_runtime/stream_tests.cpp)
  set(media_test_source_stress tests/performance/stress_tests.cpp)
  set(media_test_source_transaction tests/file_transactions/transaction_tests.cpp)
  set(media_test_source_transfer tests/file_transactions/transfer_tests.cpp)
  set(media_test_source_video_intelligence tests/video_processing/video_intelligence_tests.cpp)
  set(media_test_source_video_runtime tests/video_processing/video_runtime_tests.cpp)
  set(media_test_source_visual_features tests/image_processing/visual_features_tests.cpp)
  set(media_test_source_watcher tests/storage_engine/watcher_tests.cpp)
  set(media_test_source_windows_capacity tests/storage_engine/windows_capacity_tests.cpp)
  set(media_test_source_workspace_index tests/similarity_search/workspace_index_tests.cpp)
  foreach(test IN ITEMS inventory foundation stress transaction cache batch budget transfer index stream recovery_catalog scheduler process_gate watcher database_crash journal_protection media_probe intelligence_foundation platform_resources containment feature_search controlled_runtime model_manifest workspace_index metadata_audit feature_job external_duplicates pipeline_protocol physical_scheduler database_concurrency allocation_fault linux_storage visual_features image_preprocess video_intelligence review_grouping persistent_ann p1_algorithms)
    add_executable(media_${test}_tests ${media_test_source_${test}})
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
  add_executable(media_fuzz tests/performance/media_fuzz.cpp)
  target_link_libraries(media_fuzz PRIVATE media_core)
  target_compile_options(media_fuzz PRIVATE -fsanitize=fuzzer,address,undefined -fno-omit-frame-pointer)
  target_link_options(media_fuzz PRIVATE -fsanitize=fuzzer,address,undefined)
endif()

add_executable(media_benchmark tests/performance/media_benchmark.cpp)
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
  add_library(media_onnx STATIC compute/model_inference/onnx_inference.cpp)
  target_include_directories(media_onnx PUBLIC interfaces)
  target_include_directories(media_onnx SYSTEM PRIVATE "${MEDIA_ONNX_INCLUDE}")
  target_link_libraries(media_onnx PUBLIC media_core PRIVATE "${MEDIA_ONNX_LIBRARY}")
  media_warnings(media_onnx)
  add_executable(media_onnx_probe applications/command_line/onnx_probe.cpp)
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
  add_library(media_ann STATIC compute/similarity_search/ann_index.cpp)
  target_include_directories(media_ann PUBLIC interfaces)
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
    add_executable(media_ann_tests tests/similarity_search/ann_index_tests.cpp)
    target_link_libraries(media_ann_tests PRIVATE media_ann)
    media_warnings(media_ann_tests)
    add_test(NAME ann_index COMMAND media_ann_tests)
    set_tests_properties(ann_index PROPERTIES TIMEOUT 120)
  endif()
endif()

if(BUILD_TESTING)
  add_executable(media_resident_soak tests/performance/resident_soak.cpp)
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
  add_executable(media_library_review applications/command_line/library_review.cpp)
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
  include(applications/desktop/sources.cmake)
  qt_add_executable(media_desktop WIN32 ${MEDIA_DESKTOP_SOURCES})
  set_target_properties(media_desktop PROPERTIES AUTORCC ON)
  target_link_libraries(media_desktop PRIVATE Qt6::Widgets Qt6::Sql dwmapi ole32 shell32 gdi32 uuid)
  if(TARGET Qt6::Multimedia)
    target_link_libraries(media_desktop PRIVATE Qt6::Multimedia)
    target_compile_definitions(media_desktop PRIVATE MEDIA_AUDIO_PLAYBACK=1)
  endif()
  media_warnings(media_desktop)
  media_deploy_desktop_runtime(media_desktop)
  add_dependencies(media_desktop media_cli media_library_review media_archive_review media_bmp_worker media_video_worker)
  target_compile_definitions(media_desktop PRIVATE MEDIA_DESKTOP_NATIVE_PREVIEW=1)
  if(BUILD_TESTING)
    add_test(NAME desktop_smoke COMMAND media_desktop --smoke)
    add_test(NAME desktop_review_self_test COMMAND media_desktop --self-test)
    set_tests_properties(desktop_smoke desktop_review_self_test PROPERTIES
      TIMEOUT 60
      ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_PLUGIN_PATH=$<TARGET_FILE_DIR:media_desktop>/qt-plugins;QT_QPA_PLATFORM_PLUGIN_PATH=$<TARGET_FILE_DIR:media_desktop>/qt-plugins/platforms")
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
