cmake_minimum_required(VERSION 3.20)

project(coursework_variant_33 C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS ON)

add_compile_options(-Wall -Wextra -Wpedantic)

find_path(YAML_INCLUDE_DIR yaml.h REQUIRED)
find_library(YAML_LIBRARY yaml REQUIRED)

add_executable(dag_scheduler
    src/main.c
    src/config.c
    src/graph.c
    src/scheduler.c
)
target_include_directories(dag_scheduler PRIVATE "${YAML_INCLUDE_DIR}")
target_link_libraries(dag_scheduler PRIVATE "${YAML_LIBRARY}")
