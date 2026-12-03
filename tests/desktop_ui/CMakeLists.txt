cmake_minimum_required(VERSION 3.24)
project(media_desktop_ui LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
find_package(Qt6 6.5 REQUIRED COMPONENTS Widgets Sql)

qt_add_executable(media_desktop_ui WIN32 ../../applications/desktop/main.cpp)
target_link_libraries(media_desktop_ui PRIVATE Qt6::Widgets Qt6::Sql)
if(MSVC)
  target_compile_options(media_desktop_ui PRIVATE /W4 /WX /permissive- /utf-8)
endif()
