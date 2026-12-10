#include "message.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    char* key;
    int value;
} DictionaryEntry;

typedef struct {
    DictionaryEntry* entries;
    size_t count;
} Dictionary;

typedef struct {
    unsigned int internal_id;
    void* send_socket;
} Connection;

enum { PARENT, LEFT_CHILD, RIGHT_CHILD, CONNECTION_COUNT };

typedef struct {
    const char* directory;
    unsigned int internal_id;
    void* context;
    void* controller_socket;
    Connection connections[CONNECTION_COUNT];
    Dictionary dictionary;
    int heartbit_interval_ms;
    uint64_t heartbit_generation;
    int64_t next_heartbit_ms;
} Worker;

MessageType execute_dictionary_command(Dictionary* dictionary, const char* key, Message* message) {
    if (key == NULL) {
        return REPLY_ERROR;
    }

    for (size_t i = 0; i < dictionary->count; ++i) {
        DictionaryEntry* entry = &dictionary->entries[i];

        if (strcmp(entry->key, key) != 0) {
            continue;
        }

        if (message->type == GET_VALUE) {
            message->value = entry->value;
            return REPLY_VALUE;
        }

        entry->value = message->value;
        return REPLY_OK;
    }

    if (message->type == GET_VALUE) {
        return REPLY_MISSING;
    }

    char* copy = strdup(key);

    if (copy == NULL) {
        return REPLY_ERROR;
    }

    DictionaryEntry* entries = realloc(dictionary->entries, (dictionary->count + 1) * sizeof(*entries));

    if (entries == NULL) {
        free(copy);
        return REPLY_ERROR;
    }

    dictionary->entries = entries;
    entries[dictionary->count++] = (DictionaryEntry){copy, message->value};
    return REPLY_OK;
}

int configure_worker_links(Worker* worker, Links links) {
    Connection* current = worker->connections;
    Connection next[CONNECTION_COUNT] = {
        [PARENT] = {.internal_id = links.parent},
        [LEFT_CHILD] = {.internal_id = links.children[0]},
        [RIGHT_CHILD] = {.internal_id = links.children[1]}
    };

    for (size_t i = 0; i < CONNECTION_COUNT; ++i) {
        if (current[i].internal_id == next[i].internal_id) {
            next[i].send_socket = current[i].send_socket;
        } else if (next[i].internal_id == 0) {
            next[i].send_socket = i == PARENT ? worker->controller_socket : NULL;
        } else {
            next[i].send_socket = open_ipc_socket(worker->context, worker->directory, next[i].internal_id, ZMQ_PUSH);

            if (next[i].send_socket == NULL) {
                for (size_t j = 0; j < i; ++j) {
                    if (next[j].send_socket != NULL && next[j].send_socket != worker->controller_socket &&
                        next[j].send_socket != current[j].send_socket) {
                        zmq_close(next[j].send_socket);
                    }
                }

                return 0;
            }
        }
    }

    for (size_t i = 0; i < CONNECTION_COUNT; ++i) {
        void* old = current[i].send_socket;

        if (old != NULL && old != worker->controller_socket && old != next[i].send_socket) {
            zmq_close(old);
        }

        current[i] = next[i];
    }

    return 1;
}

void apply_heartbit_settings(Worker* worker, const Message* message) {
    if (message->heartbit_generation > worker->heartbit_generation) {
        worker->heartbit_generation = message->heartbit_generation;
        worker->heartbit_interval_ms = message->value;
        worker->next_heartbit_ms = monotonic_ms() + worker->heartbit_interval_ms;
    }
}

void handle_worker_packet(Worker* worker, Packet* packet) {
    Message* message = &packet->message;
    void* parent = worker->connections[PARENT].send_socket;

    switch (message->type) {
        case CONFIGURE:
            if (configure_worker_links(worker, message->links)) {
                apply_heartbit_settings(worker, message);
                message->type = REPLY_OK;
            } else {
                message->type = REPLY_ERROR;
            }

            send_message(worker->controller_socket, message, NULL);
            break;
        case SET_HEARTBIT:
            apply_heartbit_settings(worker, message);
            break;
        case PING:
        case GET_VALUE:
        case SET_VALUE:
            if (monotonic_ms() - message->sent_at_ms >= REQUEST_TIMEOUT_MS) {
                break;
            }

            if (message->path > 1) {
                void* child = worker->connections[LEFT_CHILD + (message->path & 1)].send_socket;
                message->path >>= 1;
                send_message(child, message, packet->key);
                break;
            }

            if (message->type == PING) {
                message->type = REPLY_OK;
            } else {
                message->type = execute_dictionary_command(&worker->dictionary, packet->key, message);
            }

            send_message(parent, message, message->type == REPLY_MISSING ? packet->key : NULL);
            break;
        case HEARTBIT:
        case REPLY_OK:
        case REPLY_VALUE:
        case REPLY_MISSING:
        case REPLY_ERROR:
            send_message(parent, message, packet->key);
            break;
    }
}

int run_worker(Worker* worker, void* inbox) {
    zmq_pollitem_t item = {.socket = inbox, .events = ZMQ_POLLIN};

    while (!is_stop_requested()) {
        int timeout = POLL_INTERVAL_MS;
        int64_t now = monotonic_ms();

        if (worker->heartbit_interval_ms > 0) {
            if (now >= worker->next_heartbit_ms) {
                Message message = {
                    .type = HEARTBIT,
                    .sender_internal_id = worker->internal_id,
                    .heartbit_generation = worker->heartbit_generation,
                    .sent_at_ms = now
                };
                send_message(worker->connections[PARENT].send_socket, &message, NULL);
                worker->next_heartbit_ms = now + worker->heartbit_interval_ms;
            }

            int64_t wait = worker->next_heartbit_ms - now;

            if (wait < timeout) {
                timeout = (int)wait;
            }
        }

        int ready = zmq_poll(&item, 1, timeout);

        if (ready == -1 && errno != EINTR) {
            perror("zmq_poll");
            return 1;
        }

        if (ready > 0) {
            Packet packet;
            int received = receive_packet(inbox, &packet);

            if (received == -1) {
                perror("zmq_msg_recv");
                return 1;
            }

            if (received > 0) {
                handle_worker_packet(worker, &packet);
                zmq_msg_close(&packet.frame);
            }
        }
    }

    return 0;
}

int main(int argc, char* argv[]) {
    int internal_id;

    if (argc != 3 || !parse_int(argv[2], &internal_id) || internal_id <= 0) {
        fprintf(stderr, "Usage: %s directory token\n", argv[0]);
        return 1;
    }

    if (!install_signal_handlers()) {
        return 1;
    }

    Worker worker = {.directory = argv[1], .internal_id = (unsigned int)internal_id, .context = zmq_ctx_new()};

    if (worker.context == NULL) {
        perror("zmq_ctx_new");
        return 1;
    }

    void* inbox = open_ipc_socket(worker.context, worker.directory, worker.internal_id, ZMQ_PULL);
    worker.controller_socket = open_ipc_socket(worker.context, worker.directory, 0, ZMQ_PUSH);
    worker.connections[PARENT].send_socket = worker.controller_socket;
    int status = 1;

    if (inbox != NULL && worker.controller_socket != NULL) {
        status = run_worker(&worker, inbox);
    } else {
        perror("ZeroMQ");
    }

    for (size_t i = 0; i < worker.dictionary.count; ++i) {
        free(worker.dictionary.entries[i].key);
    }

    free(worker.dictionary.entries);

    for (size_t i = 0; i < CONNECTION_COUNT; ++i) {
        void* socket = worker.connections[i].send_socket;

        if (socket != NULL && socket != worker.controller_socket) {
            zmq_close(socket);
        }
    }

    if (worker.controller_socket != NULL) {
        zmq_close(worker.controller_socket);
    }

    if (inbox != NULL) {
        zmq_close(inbox);
    }

    zmq_ctx_term(worker.context);
    return status;
}
