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
  core/src/private_workspace.cpp
  core/src/worker_containment.cpp
)
target_include_directories(media_core PUBLIC core/include)
target_link_libraries(media_core PRIVATE Threads::Threads)
if(WIN32)
  target_compile_definitions(media_core PRIVATE _WIN32_WINNT=0x0A00 WINVER=0x0A00)
  target_link_libraries(media_core PRIVATE bcrypt winsqlite3 crypt32 advapi32)
else()
  find_package(OpenSSL REQUIRED COMPONENTS Crypto)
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

if(BUILD_TESTING)
  foreach(test IN ITEMS inventory foundation stress transaction cache batch budget transfer index stream recovery_catalog scheduler process_gate watcher database_crash journal_protection media_probe intelligence_foundation platform_resources containment)
    add_executable(media_${test}_tests tests/${test}_tests.cpp)
    target_link_libraries(media_${test}_tests PRIVATE media_core)
    media_warnings(media_${test}_tests)
    add_test(NAME ${test} COMMAND media_${test}_tests)
    set_tests_properties(${test} PROPERTIES TIMEOUT 90)
  endforeach()
endif()
