#include "scheduler.h"

#include <stdio.h>

int main(int argc, char* argv[]) {
    if (argc != 2) {
        fprintf(stderr, "Использование: %s CONFIG.yaml\n", argv[0]);
        return 1;
    }
    Graph graph = {0};
    int ok = read_config(argv[1], &graph) && validate_graph(&graph) && run_graph(&graph);
    free_graph(&graph);
    return ok ? 0 : 1;
}
