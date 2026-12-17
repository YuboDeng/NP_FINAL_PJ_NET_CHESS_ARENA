cmake_minimum_required(VERSION 3.16)
project(NetChessArena LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_package(Qt6 REQUIRED COMPONENTS Widgets)
find_package(nlohmann_json REQUIRED)
find_package(Threads REQUIRED)
include(CTest)

if(WIN32)
    set(NET_SOURCE ../client/src/net_client_win.cpp)
else()
    set(NET_SOURCE ../client/src/net_client.cpp)
endif()

add_library(arena_net STATIC ${NET_SOURCE})
target_include_directories(arena_net PUBLIC ../client/include)
target_link_libraries(arena_net PUBLIC nlohmann_json::nlohmann_json)
if(WIN32)
    target_compile_definitions(arena_net PUBLIC NOMINMAX WIN32_LEAN_AND_MEAN)
    target_link_libraries(arena_net PUBLIC ws2_32)
endif()

add_library(arena_common STATIC
    src/arena_client.cpp src/board.cpp src/window.cpp
    ../client/src/chess_util.cpp ../client/src/client_state.cpp)
target_include_directories(arena_common PUBLIC include ../client/include ../server/third_party/chess)
target_compile_definitions(arena_common PUBLIC QT_NO_KEYWORDS)
target_link_libraries(arena_common PUBLIC arena_net Qt6::Widgets Threads::Threads)

qt_add_executable(arena WIN32 src/main.cpp)
target_link_libraries(arena PRIVATE arena_common)

if(BUILD_TESTING)
    find_package(Qt6 REQUIRED COMPONENTS Test)
    add_executable(test_gui tests/test_gui.cpp)
    target_link_libraries(test_gui PRIVATE arena_common Qt6::Test)
    add_test(NAME gui_mock COMMAND test_gui)
    set_tests_properties(gui_mock PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 90)
    add_executable(test_net ../client/tests/test_net.cpp)
    target_link_libraries(test_net PRIVATE arena_net)
    add_test(NAME net_framing COMMAND test_net)
    set_tests_properties(net_framing PROPERTIES TIMEOUT 90)
endif()
