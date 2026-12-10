cmake_minimum_required(VERSION 3.20)

project(lab_06_07_08_variant_42 C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS ON)

add_compile_options(-Wall -Wextra -Wpedantic)

find_path(ZEROMQ_INCLUDE_DIR zmq.h REQUIRED)
find_library(ZEROMQ_LIBRARY zmq REQUIRED)

add_executable(lab678_controller
    src/controller.c
    src/controller_commands.c
    src/controller_network.c
    src/controller_nodes.c
    src/message.c
)
add_executable(lab678_worker src/worker.c src/message.c)
add_dependencies(lab678_controller lab678_worker)

foreach(target lab678_controller lab678_worker)
    target_include_directories(${target} PRIVATE "${ZEROMQ_INCLUDE_DIR}")
    target_link_libraries(${target} PRIVATE "${ZEROMQ_LIBRARY}")
endforeach()
