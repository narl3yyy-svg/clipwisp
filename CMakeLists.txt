cmake_minimum_required(VERSION 3.20)
project(clipwisp VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)

find_package(Qt6 REQUIRED COMPONENTS Core Gui DBus)
find_package(LayerShellQt REQUIRED)

add_executable(clipwisp src/main.cpp)
target_link_libraries(clipwisp PRIVATE Qt6::Core Qt6::Gui Qt6::DBus LayerShellQt::Interface)

option(CLIPWISP_TEST_HOOKS "Build-in test switches for unattended leak and timing runs (never install this)" OFF)
if(CLIPWISP_TEST_HOOKS)
    target_compile_definitions(clipwisp PRIVATE CLIPWISP_TEST_HOOKS)
endif()

install(TARGETS clipwisp RUNTIME DESTINATION bin)
