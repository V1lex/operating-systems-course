#include "controller.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/wait.h>
#include <unistd.h>

void collect_finished_workers(Controller* controller) {
    pid_t pid;

    while ((pid = waitpid(-1, NULL, WNOHANG)) > 0) {
        for (size_t i = 1; i <= controller->count; ++i) {
            if (controller->nodes[i].pid == pid) {
                controller->nodes[i].pid = 0;
                break;
            }
        }
    }
}

void print_request_result(const Request* request, MessageType reply, const Packet* packet) {
    int id = request->node_id;

    if (request->type == PING) {
        printf("Ok: %d\n", reply == REPLY_OK);
    } else if (reply == REPLY_OK) {
        printf("Ok:%d\n", id);
    } else if (reply == REPLY_VALUE) {
        printf("Ok:%d: %d\n", id, packet->message.value);
    } else if (reply == REPLY_MISSING) {
        printf("Ok:%d: '%s' not found\n", id, packet->key);
    } else {
        printf("Error:%d: %s\n", id, reply == 0 ? "Node is unavailable" : "Cannot execute command");
    }
}

void handle_controller_packet(Controller* controller, const Packet* packet) {
    const Message* message = &packet->message;

    if (message->type == HEARTBIT) {
        if (message->heartbit_generation != controller->heartbit_generation ||
            monotonic_ms() - message->sent_at_ms >= 4LL * controller->heartbit_interval_ms) {
            return;
        }

        for (size_t i = 1; i <= controller->count; ++i) {
            Node* node = &controller->nodes[i];

            if (node->internal_id == message->sender_internal_id && message->sent_at_ms >= node->last_heartbit_ms) {
                node->last_heartbit_ms = message->sent_at_ms;
                node->unavailable_reported = 0;
                break;
            }
        }

        return;
    }

    if (message->request_id == controller->waiting_request_id && controller->waiting_request_id != 0) {
        controller->sync_reply = message->type;
        return;
    }

    Request** current = &controller->pending_requests;

    while (*current != NULL) {
        Request* request = *current;

        if (request->request_id == message->request_id) {
            print_request_result(request, message->type, packet);
            *current = request->next;
            free(request);
            return;
        }

        current = &request->next;
    }
}

int check_deadlines(Controller* controller) {
    int64_t now = monotonic_ms();
    int timeout = POLL_INTERVAL_MS;
    Request** current = &controller->pending_requests;

    while (*current != NULL) {
        Request* request = *current;
        int64_t wait = request->deadline_ms - now;

        if (wait <= 0) {
            print_request_result(request, 0, NULL);
            *current = request->next;
            free(request);
            continue;
        }

        if (wait < timeout) {
            timeout = (int)wait;
        }

        current = &request->next;
    }

    if (controller->heartbit_interval_ms > 0) {
        for (size_t i = 1; i <= controller->count; ++i) {
            Node* node = &controller->nodes[i];

            if (node->last_heartbit_ms == 0 || node->unavailable_reported) {
                continue;
            }

            int64_t wait = node->last_heartbit_ms + 4LL * controller->heartbit_interval_ms - now;

            if (wait <= 0) {
                printf("Heartbit: node %d is unavailable now\n", node->id);
                node->unavailable_reported = 1;
            } else if (wait < timeout) {
                timeout = (int)wait;
            }
        }
    }

    return timeout;
}

int poll_events(Controller* controller, int watch_stdin, int timeout) {
    zmq_pollitem_t items[] = {
        {.socket = controller->inbox, .events = ZMQ_POLLIN},
        {.fd = STDIN_FILENO, .events = ZMQ_POLLIN}
    };

    int ready = zmq_poll(items, watch_stdin ? 2 : 1, timeout);

    if (ready == -1 && errno != EINTR) {
        perror("zmq_poll");
        controller->fatal_error = 1;
    }

    if (ready <= 0) {
        return 0;
    }

    if (items[0].revents & ZMQ_POLLIN) {
        for (int i = 0; i < 64; ++i) {
            Packet packet;
            int received = receive_packet(controller->inbox, &packet);

            if (received <= 0) {
                if (received == -1) {
                    perror("zmq_msg_recv");
                    controller->fatal_error = 1;
                }

                break;
            }

            handle_controller_packet(controller, &packet);
            zmq_msg_close(&packet.frame);
        }
    }

    return watch_stdin && (items[1].revents & (ZMQ_POLLIN | ZMQ_POLLERR));
}

MessageType send_request_and_wait(Controller* controller, void* socket, Message message) {
    message.request_id = ++controller->last_request_id;
    message.sent_at_ms = monotonic_ms();

    if (!send_message(socket, &message, NULL)) {
        return 0;
    }

    controller->waiting_request_id = message.request_id;
    controller->sync_reply = 0;
    int64_t deadline = message.sent_at_ms + REQUEST_TIMEOUT_MS;
    int timeout = 0;

    while (controller->sync_reply == 0 && !is_stop_requested() && !controller->fatal_error) {
        poll_events(controller, 0, timeout);
        collect_finished_workers(controller);
        timeout = check_deadlines(controller);
        int64_t remaining = deadline - monotonic_ms();

        if (remaining <= 0) {
            break;
        }

        if (remaining < timeout) {
            timeout = (int)remaining;
        }
    }

    controller->waiting_request_id = 0;
    return controller->sync_reply;
}

int is_available(Controller* controller, size_t position) {
    collect_finished_workers(controller);

    if (controller->nodes[position].pid == 0 || controller->nodes[1].pid == 0) {
        return 0;
    }

    Message message = {.type = PING, .path = position};
    return send_request_and_wait(controller, controller->nodes[1].send_socket, message) == REPLY_OK;
}

void wait_for_pending_requests(Controller* controller) {
    int timeout = 0;

    while (controller->pending_requests != NULL && !is_stop_requested() && !controller->fatal_error) {
        poll_events(controller, 0, timeout);
        collect_finished_workers(controller);
        timeout = check_deadlines(controller);
    }
}

void start_heartbit(Controller* controller, int interval) {
    controller->heartbit_interval_ms = interval;
    int64_t now = monotonic_ms();
    ++controller->heartbit_generation;
    Message message = {
        .type = SET_HEARTBIT,
        .value = interval,
        .heartbit_generation = controller->heartbit_generation
    };

    int send_error = 0;

    for (size_t i = 1; i <= controller->count; ++i) {
        controller->nodes[i].last_heartbit_ms = now;
        controller->nodes[i].unavailable_reported = 0;

        if (controller->nodes[i].pid > 0 && !send_message(controller->nodes[i].send_socket, &message, NULL)) {
            send_error = 1;
        }
    }

    if (send_error) {
        puts("Error: Cannot configure heartbit");
    } else {
        puts("Ok");
    }
}

