#pragma once

#include <signal.h>
#include <stddef.h>
#include <stdint.h>
#include <zmq.h>

#define POLL_INTERVAL_MS 50
#define REQUEST_TIMEOUT_MS 1000

typedef enum {
    CONFIGURE = 1,
    SET_HEARTBIT,
    PING,
    GET_VALUE,
    SET_VALUE,
    HEARTBIT,
    REPLY_OK,
    REPLY_VALUE,
    REPLY_MISSING,
    REPLY_ERROR
} MessageType;

typedef struct {
    unsigned int parent;
    unsigned int children[2];
} Links;

typedef struct {
    MessageType type;
    uint64_t request_id;
    uint64_t heartbit_generation;
    int64_t sent_at_ms;
    size_t path;
    unsigned int sender_internal_id;
    int value;
    Links links;
} Message;

typedef struct {
    zmq_msg_t frame;
    Message message;
    const char* key;
} Packet;

extern sig_atomic_t stop_requested;

int install_signal_handlers(void);
int parse_int(const char* text, int* value);
int64_t monotonic_ms(void);
void* open_ipc_socket(void* context, const char* directory, unsigned int internal_id, int type);
void remove_ipc_endpoint(const char* directory, unsigned int internal_id);
int send_message(void* socket, const Message* message, const char* key);
int receive_packet(void* socket, Packet* packet);
