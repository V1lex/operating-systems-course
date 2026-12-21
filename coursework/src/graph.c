#include "scheduler.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

size_t find_job(const Graph* graph, const char* name) {
    for (size_t i = 0; i < graph->count; i++) {
        if (strcmp(graph->jobs[i].name, name) == 0) {
            return i;
        }
    }
    return graph->count;
}

int contains_barrier(const Graph* graph, const char* name) {
    for (size_t i = 0; i < graph->barrier_count; i++) {
        if (strcmp(graph->barriers[i], name) == 0) {
            return 1;
        }
    }
    return 0;
}

int connected(const Graph* graph) {
    size_t* queue = malloc(graph->count * sizeof(*queue));
    unsigned char* visited = calloc(graph->count, 1);
    if (queue == NULL || visited == NULL) {
        free(queue);
        free(visited);
        return 0;
    }

    size_t head = 0, tail = 0;
    queue[tail++] = 0;
    visited[0] = 1;
    while (head < tail) {
        size_t current = queue[head++];
        for (size_t i = 0; i < graph->count; i++) {
            if (!visited[i] && (graph->edges[current * graph->count + i] || graph->edges[i * graph->count + current])) {
                visited[i] = 1;
                queue[tail++] = i;
            }
        }
    }
    free(queue);
    free(visited);
    return tail == graph->count;
}

int acyclic(const Graph* graph) {
    size_t* degree = calloc(graph->count, sizeof(*degree));
    size_t* queue = malloc(graph->count * sizeof(*queue));
    if (degree == NULL || queue == NULL) {
        free(degree);
        free(queue);
        return 0;
    }

    for (size_t i = 0; i < graph->count; i++) {
        for (size_t j = 0; j < graph->count; j++) {
            degree[j] += graph->edges[i * graph->count + j];
        }
    }
    size_t head = 0, tail = 0;
    for (size_t i = 0; i < graph->count; i++) {
        if (degree[i] == 0) {
            queue[tail++] = i;
        }
    }
    while (head < tail) {
        size_t current = queue[head++];
        for (size_t i = 0; i < graph->count; i++) {
            if (graph->edges[current * graph->count + i] && --degree[i] == 0) {
                queue[tail++] = i;
            }
        }
    }
    free(degree);
    free(queue);
    return tail == graph->count;
}

int validate_graph(Graph* graph) {
    if (graph->count == 0) {
        fprintf(stderr, "Ошибка: граф задач пуст.\n");
        return 0;
    }

    if (graph->count > SIZE_MAX / graph->count || graph->count > SIZE_MAX / sizeof(size_t)) {
        fprintf(stderr, "Ошибка: слишком много задач.\n");
        return 0;
    }
    graph->edges = calloc(graph->count * graph->count, 1);
    if (graph->edges == NULL) {
        perror("calloc");
        return 0;
    }

    for (size_t i = 0; i < graph->barrier_count; i++) {
        for (size_t j = 0; j < i; j++) {
            if (strcmp(graph->barriers[i], graph->barriers[j]) == 0) {
                fprintf(stderr, "Ошибка: повторное имя барьера %s.\n", graph->barriers[i]);
                return 0;
            }
        }
    }
    for (size_t i = 0; i < graph->count; i++) {
        Job* job = &graph->jobs[i];
        for (size_t j = 0; j < i; j++) {
            if (strcmp(job->name, graph->jobs[j].name) == 0) {
                fprintf(stderr, "Ошибка: повторное имя задачи %s.\n", job->name);
                return 0;
            }
        }
        if (job->barrier != NULL && !contains_barrier(graph, job->barrier)) {
            fprintf(stderr, "Ошибка: неизвестный барьер %s.\n", job->barrier);
            return 0;
        }
        for (size_t j = 0; j < job->dependency_count; j++) {
            size_t dependency = find_job(graph, job->dependencies[j]);
            if (dependency == graph->count || graph->edges[dependency * graph->count + i]) {
                fprintf(stderr, "Ошибка: неизвестная или повторная зависимость %s у %s.\n", job->dependencies[j],
                        job->name);
                return 0;
            }
            graph->edges[dependency * graph->count + i] = 1;
        }
    }

    if (!connected(graph)) {
        fprintf(stderr, "Ошибка: граф задач несвязный.\n");
        return 0;
    }
    if (!acyclic(graph)) {
        fprintf(stderr, "Ошибка: граф задач содержит цикл.\n");
        return 0;
    }

    /* Зависимые задачи ждут всех участников соответствующего барьера. */
    for (size_t i = 0; i < graph->count; i++) {
        if (graph->jobs[i].barrier == NULL) {
            continue;
        }
        for (size_t j = 0; j < graph->count; j++) {
            if (!graph->edges[i * graph->count + j]) {
                continue;
            }
            for (size_t k = 0; k < graph->count; k++) {
                if (graph->jobs[k].barrier != NULL && strcmp(graph->jobs[i].barrier, graph->jobs[k].barrier) == 0) {
                    graph->edges[k * graph->count + j] = 1;
                }
            }
        }
    }
    if (!acyclic(graph)) {
        fprintf(stderr, "Ошибка: зависимости с учётом барьеров содержат цикл.\n");
        return 0;
    }
    return 1;
}
