#include "controller.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

void send_async_request(Controller* controller, int id, MessageType type, const char* key, int value) {
    size_t position = find_node_position(controller, id);

    if (position == 0) {
        if (type == PING) {
            puts("Error: Not found");
        } else {
            printf("Error:%d: Not found\n", id);
        }

        return;
    }

    Request* request = malloc(sizeof(*request));

    if (request == NULL) {
        puts("Error: Cannot allocate request");
        return;
    }

    uint64_t request_id = ++controller->last_request_id;
    int64_t now = monotonic_ms();
    *request = (Request){
        .next = controller->pending_requests, .request_id = request_id, .node_id = id,
        .type = type, .deadline_ms = now + REQUEST_TIMEOUT_MS
    };
    Message message = {
        .type = type, .request_id = request_id, .path = position, .value = value, .sent_at_ms = now
    };

    if (controller->nodes[position].pid == 0 || controller->nodes[1].pid == 0 ||
        !send_message(controller->nodes[1].send_socket, &message, key)) {
        print_request_result(request, 0, NULL);
        free(request);
        return;
    }

    controller->pending_requests = request;
}

void execute_command(Controller* controller, char* line) {
    const char* separators = " \t\r\n\v\f";
    char* rest;
    const char* command = strtok_r(line, separators, &rest);

    if (command == NULL) {
        return;
    }

    const char* first = strtok_r(NULL, separators, &rest);
    const char* second = strtok_r(NULL, separators, &rest);
    const char* third = strtok_r(NULL, separators, &rest);
    const char* extra = strtok_r(NULL, separators, &rest);
    int id;
    int value = 0;

    if (strcmp(command, "create") == 0) {
        if (!parse_int(first, &id) || (second != NULL && !parse_int(second, &value)) || third != NULL) {
            puts("Error: Invalid arguments");
        } else {
            create_node(controller, id);
        }
    } else if (strcmp(command, "remove") == 0 || strcmp(command, "ping") == 0) {
        if (!parse_int(first, &id) || second != NULL) {
            puts("Error: Invalid arguments");
        } else if (strcmp(command, "remove") == 0) {
            remove_node(controller, id);
        } else {
            send_async_request(controller, id, PING, NULL, 0);
        }
    } else if (strcmp(command, "exec") == 0) {
        const char* alphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789";

        if (!parse_int(first, &id)) {
            puts("Error: Invalid arguments");
        } else if (second == NULL || second[strspn(second, alphabet)] != '\0' ||
                   (third != NULL && !parse_int(third, &value)) || extra != NULL) {
            printf("Error:%d: Invalid arguments\n", id);
        } else {
            send_async_request(controller, id, third == NULL ? GET_VALUE : SET_VALUE, second, value);
        }
    } else if (strcmp(command, "heartbit") == 0) {
        if (!parse_int(first, &value) || value <= 0 || second != NULL) {
            puts("Error: Invalid arguments");
        } else {
            start_heartbit(controller, value);
        }
    } else {
        puts("Error: Unknown command");
    }
}

int read_commands(Controller* controller, InputBuffer* input) {
    char buffer[4096];
    ssize_t received = read(STDIN_FILENO, buffer, sizeof(buffer));

    if (received == -1) {
        if (errno == EINTR) {
            return 1;
        }

        perror("read");
        controller->fatal_error = 1;
        return 0;
    }

    for (ssize_t i = 0; i < received && !is_stop_requested() && !controller->fatal_error; ++i) {
        if (input->length + 1 >= input->capacity) {
            size_t capacity = input->capacity == 0 ? sizeof(buffer) : input->capacity * 2;
            char* line = realloc(input->line, capacity);

            if (line == NULL) {
                perror("realloc");
                controller->fatal_error = 1;
                return 0;
            }

            input->line = line;
            input->capacity = capacity;
        }

        if (buffer[i] == '\n') {
            input->line[input->length] = '\0';
            execute_command(controller, input->line);
            input->length = 0;
            collect_finished_workers(controller);
            poll_events(controller, 0, 0);
            check_deadlines(controller);
        } else {
            input->line[input->length++] = buffer[i];
        }
    }

    if (received == 0 && input->length > 0) {
        input->line[input->length] = '\0';
        execute_command(controller, input->line);
    }

    return received > 0;
}

