#pragma once

#include <stddef.h>
#include <sys/types.h>

typedef struct {
    char* name;
    char* command;
    char* barrier;
    char** dependencies;
    size_t dependency_count;
    pid_t pid;
    int finished;
} Job;

typedef struct {
    Job* jobs;
    size_t count;
    char** barriers;
    size_t barrier_count;
    size_t limit;
    unsigned char* edges;
} Graph;

int read_config(const char* filename, Graph* graph);
int validate_graph(Graph* graph);
int run_graph(Graph* graph);
void free_graph(Graph* graph);
