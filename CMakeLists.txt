cmake_minimum_required(VERSION 3.16)
project(llm-penpal VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(Qt6 REQUIRED COMPONENTS Core Gui Widgets Network)
qt_standard_project_setup()

qt_add_executable(llm-penpal WIN32
    src/main.cpp
    src/config.h src/config.cpp
    src/copymenu.h src/copymenu.cpp
    src/session.h src/session.cpp
    src/chatclient.h src/chatclient.cpp
    src/messagewidget.h src/messagewidget.cpp
    src/chatview.h src/chatview.cpp
    src/settingsdialog.h src/settingsdialog.cpp
    src/mainwindow.h src/mainwindow.cpp
)

if(WIN32)
    target_sources(llm-penpal PRIVATE windows/llm-penpal.rc) # the icon
endif()

target_compile_definitions(llm-penpal PRIVATE LLM_PENPAL_VERSION="${PROJECT_VERSION}")
target_link_libraries(llm-penpal PRIVATE Qt6::Core Qt6::Gui Qt6::Widgets Qt6::Network)

if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(llm-penpal PRIVATE -Wall -Wextra)
    # Strip symbols from release builds.
    target_link_options(llm-penpal PRIVATE $<$<OR:$<CONFIG:Release>,$<CONFIG:MinSizeRel>>:-s>)
endif()

install(TARGETS llm-penpal RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})

# The tests need the library Qt Test. The reduced Qt for Windows does not have it.
find_package(Qt6 QUIET OPTIONAL_COMPONENTS Test)
if(TARGET Qt6::Test AND NOT CMAKE_CROSSCOMPILING)
    enable_testing()
    qt_add_executable(tests
        tests/tests.cpp
        src/config.h src/config.cpp
        src/session.h src/session.cpp
        src/chatclient.h src/chatclient.cpp
        src/copymenu.h src/copymenu.cpp
        src/messagewidget.h src/messagewidget.cpp
    )
    target_include_directories(tests PRIVATE src)
    target_compile_definitions(tests PRIVATE LLM_PENPAL_VERSION="${PROJECT_VERSION}")
    target_link_libraries(tests PRIVATE Qt6::Core Qt6::Gui Qt6::Widgets Qt6::Network Qt6::Test)
    add_test(NAME tests COMMAND tests)
endif()
