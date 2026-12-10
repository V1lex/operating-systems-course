#include "message.h"

#include <errno.h>
#include <limits.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

sig_atomic_t stop_requested = 0;

void handle_signal(int signal_number) {
    (void)signal_number;
    stop_requested = 1;
}

int is_stop_requested(void) {
    return stop_requested;
}

int install_signal_handlers(void) {
    struct sigaction action = {0};
    action.sa_handler = handle_signal;

    if (sigemptyset(&action.sa_mask) == -1 ||
        sigaction(SIGINT, &action, NULL) == -1 ||
        sigaction(SIGTERM, &action, NULL) == -1) {
        perror("sigaction");
        return 0;
    }

    return 1;
}

int parse_int(const char* text, int* value) {
    if (text == NULL) {
        return 0;
    }

    char* end;
    errno = 0;
    long parsed = strtol(text, &end, 10);

    if (end == text || *end != '\0' || errno == ERANGE ||
        parsed < INT_MIN || parsed > INT_MAX) {
        return 0;
    }

    *value = (int)parsed;
    return 1;
}

int64_t monotonic_ms(void) {
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (int64_t)now.tv_sec * 1000 + now.tv_nsec / 1000000;
}

void* open_ipc_socket(void* context, const char* directory, unsigned int internal_id, int type) {
    char endpoint[64];
    int length = snprintf(endpoint, sizeof(endpoint), "ipc://%s/%u", directory, internal_id);

    if (length < 0 || (size_t)length >= sizeof(endpoint)) {
        errno = ENAMETOOLONG;
        return NULL;
    }

    void* socket = zmq_socket(context, type);

    if (socket == NULL) {
        return NULL;
    }

    int linger = 0;

    if (zmq_setsockopt(socket, ZMQ_LINGER, &linger, sizeof(linger)) == -1 ||
        (type == ZMQ_PULL ? zmq_bind(socket, endpoint) : zmq_connect(socket, endpoint)) == -1) {
        int error = errno;
        zmq_close(socket);
        errno = error;
        return NULL;
    }

    return socket;
}

void remove_ipc_endpoint(const char* directory, unsigned int internal_id) {
    char path[64];
    snprintf(path, sizeof(path), "%s/%u", directory, internal_id);

    if (unlink(path) == -1 && errno != ENOENT) {
        perror("unlink");
    }
}

int send_message(void* socket, const Message* message, const char* key) {
    if (socket == NULL) {
        return 0;
    }

    size_t length = key == NULL ? 0 : strlen(key) + 1;
    zmq_msg_t frame;

    if (zmq_msg_init_size(&frame, sizeof(*message) + length) == -1) {
        return 0;
    }

    char* data = zmq_msg_data(&frame);
    memcpy(data, message, sizeof(*message));

    if (length > 0) {
        memcpy(data + sizeof(*message), key, length);
    }

    int sent = zmq_msg_send(&frame, socket, ZMQ_DONTWAIT);
    zmq_msg_close(&frame);
    return sent != -1;
}

int receive_packet(void* socket, Packet* packet) {
    if (zmq_msg_init(&packet->frame) == -1) {
        return -1;
    }

    if (zmq_msg_recv(&packet->frame, socket, ZMQ_DONTWAIT) == -1) {
        int error = errno;
        zmq_msg_close(&packet->frame);
        errno = error;
        return error == EAGAIN || error == EINTR ? 0 : -1;
    }

    size_t length = zmq_msg_size(&packet->frame);
    const char* data = zmq_msg_data(&packet->frame);

    if (length < sizeof(Message) ||
        (length > sizeof(Message) && data[length - 1] != '\0')) {
        zmq_msg_close(&packet->frame);
        return 0;
    }

    memcpy(&packet->message, data, sizeof(Message));
    packet->key = length > sizeof(Message) ? data + sizeof(Message) : NULL;
    return 1;
}
