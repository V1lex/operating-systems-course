#include "scheduler.h"

#include <errno.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <yaml.h>

int copy_scalar(yaml_node_t* node, char** result) {
    if (node == NULL || node->type != YAML_SCALAR_NODE || node->data.scalar.length == 0 ||
        strlen((char*)node->data.scalar.value) != node->data.scalar.length) {
        return 0;
    }

    *result = strdup((char*)node->data.scalar.value);
    return *result != NULL;
}

int read_list(yaml_document_t* document, yaml_node_t* node, char*** values, size_t* count) {
    if (node == NULL || node->type != YAML_SEQUENCE_NODE) {
        return 0;
    }

    *count = (size_t)(node->data.sequence.items.top - node->data.sequence.items.start);
    if (*count == 0) {
        return 1;
    }

    *values = calloc(*count, sizeof(**values));
    if (*values == NULL) {
        return 0;
    }

    for (size_t i = 0; i < *count; i++) {
        if (!copy_scalar(yaml_document_get_node(document, node->data.sequence.items.start[i]), &(*values)[i])) {
            return 0;
        }
    }

    return 1;
}

int read_job(yaml_document_t* document, yaml_node_t* node, Job* job) {
    if (node == NULL || node->type != YAML_MAPPING_NODE) {
        return 0;
    }

    unsigned int seen = 0;
    for (yaml_node_pair_t* pair = node->data.mapping.pairs.start; pair < node->data.mapping.pairs.top; pair++) {
        yaml_node_t* key = yaml_document_get_node(document, pair->key);
        yaml_node_t* value = yaml_document_get_node(document, pair->value);
        if (key == NULL || key->type != YAML_SCALAR_NODE ||
            strlen((char*)key->data.scalar.value) != key->data.scalar.length) {
            return 0;
        }

        const char* text = (char*)key->data.scalar.value;
        unsigned int field;
        if (strcmp(text, "name") == 0) {
            field = 1;
        } else if (strcmp(text, "command") == 0) {
            field = 2;
        } else if (strcmp(text, "depends_on") == 0) {
            field = 4;
        } else if (strcmp(text, "barrier") == 0) {
            field = 8;
        } else {
            return 0;
        }
        if (seen & field) {
            return 0;
        }
        seen |= field;

        if (field == 1 && !copy_scalar(value, &job->name)) {
            return 0;
        }
        if (field == 2 && !copy_scalar(value, &job->command)) {
            return 0;
        }
        if (field == 4 && !read_list(document, value, &job->dependencies, &job->dependency_count)) {
            return 0;
        }
        if (field == 8 && !copy_scalar(value, &job->barrier)) {
            return 0;
        }
    }

    return (seen & 3) == 3;
}

int read_jobs(yaml_document_t* document, yaml_node_t* node, Graph* graph) {
    if (node == NULL || node->type != YAML_SEQUENCE_NODE) {
        return 0;
    }
    graph->count = (size_t)(node->data.sequence.items.top - node->data.sequence.items.start);
    if (graph->count == 0) {
        return 0;
    }
    graph->jobs = calloc(graph->count, sizeof(*graph->jobs));
    if (graph->jobs == NULL) {
        return 0;
    }

    for (size_t i = 0; i < graph->count; i++) {
        if (!read_job(document, yaml_document_get_node(document, node->data.sequence.items.start[i]),
                      &graph->jobs[i])) {
            return 0;
        }
    }
    return 1;
}

int parse_document(yaml_document_t* document, Graph* graph) {
    yaml_node_t* root = yaml_document_get_root_node(document);
    if (root == NULL || root->type != YAML_MAPPING_NODE) {
        return 0;
    }
    unsigned int seen = 0;

    for (yaml_node_pair_t* pair = root->data.mapping.pairs.start; pair < root->data.mapping.pairs.top; pair++) {
        yaml_node_t* key = yaml_document_get_node(document, pair->key);
        yaml_node_t* value = yaml_document_get_node(document, pair->value);
        if (key == NULL || key->type != YAML_SCALAR_NODE ||
            strlen((char*)key->data.scalar.value) != key->data.scalar.length) {
            return 0;
        }
        const char* text = (char*)key->data.scalar.value;
        unsigned int field;
        if (strcmp(text, "max_parallel") == 0) {
            field = 1;
        } else if (strcmp(text, "barriers") == 0) {
            field = 2;
        } else if (strcmp(text, "jobs") == 0) {
            field = 4;
        } else {
            return 0;
        }
        if (seen & field) {
            return 0;
        }
        seen |= field;

        if (field == 1) {
            if (value == NULL || value->type != YAML_SCALAR_NODE ||
                strlen((char*)value->data.scalar.value) != value->data.scalar.length) {
                return 0;
            }
            const char* number = (char*)value->data.scalar.value;
            for (const char* p = number; *p; p++) {
                if (*p < '0' || *p > '9') {
                    return 0;
                }
            }
            char* end = NULL;
            errno = 0;
            unsigned long long limit = strtoull(number, &end, 10);
            if (errno || end == number || *end || limit == 0) {
                return 0;
            }
#if SIZE_MAX < ULLONG_MAX
            if (limit > SIZE_MAX) {
                return 0;
            }
#endif
            graph->limit = (size_t)limit;
        }
        if (field == 2 && !read_list(document, value, &graph->barriers, &graph->barrier_count)) {
            return 0;
        }
        if (field == 4 && !read_jobs(document, value, graph)) {
            return 0;
        }
    }
    return (seen & 5) == 5;
}

int read_config(const char* filename, Graph* graph) {
    FILE* file = fopen(filename, "r");
    if (file == NULL) {
        perror("fopen");
        return 0;
    }

    yaml_parser_t parser;
    if (!yaml_parser_initialize(&parser)) {
        fclose(file);
        fprintf(stderr, "Ошибка инициализации YAML.\n");
        return 0;
    }
    yaml_parser_set_input_file(&parser, file);
    yaml_document_t document;
    int ok = yaml_parser_load(&parser, &document);
    if (!ok) {
        fprintf(stderr, "Ошибка YAML: %s, строка %zu.\n", parser.problem ? parser.problem : "ошибка чтения",
                parser.problem_mark.line + 1);
    } else {
        ok = parse_document(&document, graph);
        yaml_document_delete(&document);
        if (ok) {
            yaml_document_t extra;
            if (!yaml_parser_load(&parser, &extra)) {
                ok = 0;
            } else {
                if (yaml_document_get_root_node(&extra) != NULL) {
                    ok = 0;
                }
                yaml_document_delete(&extra);
            }
        }
        if (!ok) {
            fprintf(stderr, "Ошибка: некорректная структура конфигурации.\n");
        }
    }
    yaml_parser_delete(&parser);
    if (fclose(file) != 0) {
        perror("fclose");
        ok = 0;
    }
    return ok;
}

void free_graph(Graph* graph) {
    for (size_t i = 0; i < graph->count && graph->jobs != NULL; i++) {
        Job* job = &graph->jobs[i];
        free(job->name);
        free(job->command);
        free(job->barrier);
        for (size_t j = 0; j < job->dependency_count && job->dependencies != NULL; j++) {
            free(job->dependencies[j]);
        }
        free(job->dependencies);
    }
    for (size_t i = 0; i < graph->barrier_count && graph->barriers != NULL; i++) {
        free(graph->barriers[i]);
    }
    free(graph->jobs);
    free(graph->barriers);
    free(graph->edges);
}
