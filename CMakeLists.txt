cmake_minimum_required(VERSION 3.22)
project(qml-media-pinboard VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
find_package(Qt6 6.8 REQUIRED COMPONENTS Quick QuickControls2 Multimedia Network)
qt_standard_project_setup(REQUIRES 6.8)

add_library(pinboard STATIC src/board.cpp src/board.h src/instance.cpp src/instance.h src/video.cpp src/video.h)
target_link_libraries(pinboard PUBLIC Qt6::Quick Qt6::QuickControls2 Qt6::Multimedia Qt6::Network)
target_include_directories(pinboard PUBLIC src)
qt_add_executable(qml-media-pinboard src/main.cpp)
target_link_libraries(qml-media-pinboard PRIVATE pinboard)
qt_add_resources(qml-media-pinboard app_ui PREFIX "/" FILES src/Main.qml)
install(TARGETS qml-media-pinboard RUNTIME DESTINATION bin)

include(CTest)
if(BUILD_TESTING)
    find_package(Qt6 REQUIRED COMPONENTS Test)
    find_program(FFMPEG ffmpeg REQUIRED)
    find_program(WESTON weston REQUIRED)
    add_executable(board-test tests/board-test.cpp)
    target_link_libraries(board-test PRIVATE pinboard Qt6::Test)
    qt_add_resources(board-test test_ui PREFIX "/" FILES src/Main.qml)
    add_test(NAME board-workflow COMMAND board-test
        detection zoomKeepsPoint persistence corruptionAndFutureVersion uiWorkflow viewportControls
        textPersistence noteWatch editorCommand pasteTextFallbacks secondInstanceActivatesAndForwardsFiles
        staleInstanceRecovered longStateDirectory startupFailures)
    set_tests_properties(board-workflow PROPERTIES ENVIRONMENT "PINBOARD_APP=$<TARGET_FILE:qml-media-pinboard>")
    add_test(NAME wayland-shm-video
        COMMAND bash ${CMAKE_CURRENT_SOURCE_DIR}/tests/wayland.sh
            $<TARGET_FILE:qml-media-pinboard> $<TARGET_FILE:board-test> ${FFMPEG} ${WESTON})
    set_tests_properties(board-workflow wayland-shm-video PROPERTIES TIMEOUT 40)
endif()
