#include "controller.h"

#include <errno.h>
#include <limits.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

size_t find_node_position(const Controller* controller, int id) {
    for (size_t i = 1; i <= controller->count; ++i) {
        if (controller->nodes[i].id == id) {
            return i;
        }
    }

    return 0;
}

size_t highest_bit_value(size_t position) {
    size_t bit = 1;

    while (bit <= position / 2) {
        bit *= 2;
    }

    return bit;
}

size_t parent_position(size_t position) {
    size_t bit = highest_bit_value(position) / 2;
    return bit == 0 ? 0 : bit + position % bit;
}

unsigned int node_internal_id_at(const Controller* controller, size_t position) {
    return position > 0 && position <= controller->count ? controller->nodes[position].internal_id : 0;
}

int update_tree_links(Controller* controller, int stop_on_error) {
    for (size_t i = 1; i <= controller->count; ++i) {
        Node* node = &controller->nodes[i];
        size_t bit = highest_bit_value(i);
        Links links = {
            .parent = node_internal_id_at(controller, parent_position(i)),
            .children = {node_internal_id_at(controller, i + bit), node_internal_id_at(controller, i + 2 * bit)}
        };

        if (node->pid == 0 ||
            (node->links_configured && node->links.parent == links.parent &&
             node->links.children[0] == links.children[0] &&
             node->links.children[1] == links.children[1])) {
            continue;
        }

        node->links = links;
        Message message = {
            .type = CONFIGURE,
            .links = links,
            .heartbit_generation = controller->heartbit_generation,
            .value = controller->heartbit_interval_ms
        };

        node->links_configured = send_request_and_wait(controller, node->send_socket, message) == REPLY_OK;

        if (!node->links_configured && stop_on_error) {
            return 0;
        }
    }

    return 1;
}

pid_t wait_for_worker(pid_t pid, int options) {
    pid_t result;

    do {
        result = waitpid(pid, NULL, options);
    } while (result == -1 && errno == EINTR);

    return result;
}

void stop_worker(const Controller* controller, Node node) {
    zmq_close(node.send_socket);

    if (node.pid > 0 && wait_for_worker(node.pid, WNOHANG) == 0) {
        if (kill(node.pid, SIGTERM) == -1 && errno != ESRCH) {
            perror("kill");
        }

        int64_t deadline = monotonic_ms() + 200;

        while (wait_for_worker(node.pid, WNOHANG) == 0) {
            if (monotonic_ms() >= deadline) {
                if (kill(node.pid, SIGKILL) == -1 && errno != ESRCH) {
                    perror("kill");
                }

                wait_for_worker(node.pid, 0);
                break;
            }

            struct timespec delay = {.tv_nsec = 10000000};
            nanosleep(&delay, NULL);
        }
    }

    remove_ipc_endpoint(controller->directory, node.internal_id);
}

int ensure_node_capacity(Controller* controller) {
    if (controller->count + 1 < controller->capacity) {
        return 1;
    }

    size_t capacity = controller->capacity == 0 ? 8 : controller->capacity * 2;

    if (capacity > SIZE_MAX / sizeof(Node)) {
        return 0;
    }

    Node* nodes = realloc(controller->nodes, capacity * sizeof(*nodes));

    if (nodes == NULL) {
        return 0;
    }

    controller->nodes = nodes;
    controller->capacity = capacity;
    return 1;
}

void create_node(Controller* controller, int id) {
    if (find_node_position(controller, id) != 0) {
        puts("Error: Already exists");
        return;
    }

    size_t position = controller->count + 1;
    size_t parent = parent_position(position);

    if (parent != 0 && !is_available(controller, parent)) {
        puts("Error: Parent is unavailable");
        return;
    }

    if (is_stop_requested() || controller->fatal_error) {
        return;
    }

    if (controller->last_internal_id == INT_MAX || !ensure_node_capacity(controller)) {
        puts("Error: Cannot allocate node");
        return;
    }

    unsigned int internal_id = ++controller->last_internal_id;
    void* socket = open_ipc_socket(controller->context, controller->directory, internal_id, ZMQ_PUSH);

    if (socket == NULL) {
        perror("ZeroMQ");
        puts("Error: Cannot open node queue");
        return;
    }

    char internal_id_text[16];
    snprintf(internal_id_text, sizeof(internal_id_text), "%u", internal_id);
    pid_t pid = fork();

    if (pid == -1) {
        perror("fork");
        zmq_close(socket);
        puts("Error: Cannot start worker");
        return;
    }

    if (pid == 0) {
        execl("./lab678_worker", "lab678_worker", controller->directory, internal_id_text, (char*)NULL);
        _exit(1);
    }

    controller->count = position;
    controller->nodes[position] = (Node){
        .id = id, .pid = pid, .internal_id = internal_id, .send_socket = socket
    };

    int configured = update_tree_links(controller, 1);
    collect_finished_workers(controller);

    if (!configured || controller->nodes[position].pid == 0) {
        Node node = controller->nodes[controller->count--];
        update_tree_links(controller, 0);
        stop_worker(controller, node);
        puts("Error: Cannot configure worker");
        return;
    }

    controller->nodes[position].last_heartbit_ms = monotonic_ms();
    printf("Ok: %ld\n", (long)pid);
}

void remove_node(Controller* controller, int id) {
    size_t position = find_node_position(controller, id);

    if (position == 0) {
        puts("Error: Not found");
        return;
    }

    if (!is_available(controller, position)) {
        puts("Error: Node is unavailable");
        return;
    }

    wait_for_pending_requests(controller);

    if (is_stop_requested() || controller->fatal_error) {
        return;
    }

    size_t last_position = controller->count;
    size_t replacement_position = last_position;
    Node removed_node = controller->nodes[position];
    int replacement_alive = 0;

    if (position != last_position) {
        if (controller->nodes[last_position].pid == 0) {
            for (size_t i = last_position - 1; i > position; --i) {
                if (controller->nodes[i].pid > 0) {
                    replacement_position = i;
                    break;
                }
            }
        }

        replacement_alive = controller->nodes[replacement_position].pid > 0;
        controller->nodes[position] = controller->nodes[replacement_position];
        controller->nodes[replacement_position] = controller->nodes[last_position];
    }

    --controller->count;

    int updated = update_tree_links(controller, 1);
    collect_finished_workers(controller);

    if (!updated || (replacement_alive && controller->nodes[position].pid == 0)) {
        ++controller->count;

        if (position != last_position) {
            controller->nodes[last_position] = controller->nodes[replacement_position];
            controller->nodes[replacement_position] = controller->nodes[position];
        }

        controller->nodes[position] = removed_node;
        update_tree_links(controller, 0);
        puts("Error: Cannot update tree");
        return;
    }

    stop_worker(controller, removed_node);

    if (position == 1 && !replacement_alive) {
        while (controller->count > 0) {
            stop_worker(controller, controller->nodes[controller->count--]);
        }
    }

    puts("Ok");
}

