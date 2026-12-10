#pragma once

#include <sys/types.h>

#include "message.h"

typedef struct {
    int id;
    pid_t pid;
    unsigned int internal_id;
    void* send_socket;
    Links links;
    int links_configured;
    int unavailable_reported;
    int64_t last_heartbit_ms;
} Node;

typedef struct Request {
    struct Request* next;
    uint64_t request_id;
    int node_id;
    MessageType type;
    int64_t deadline_ms;
} Request;

typedef struct {
    const char* directory;
    void* context;
    void* inbox;
    Node* nodes;
    size_t count;
    size_t capacity;
    unsigned int last_internal_id;
    Request* pending_requests;
    uint64_t last_request_id;
    uint64_t waiting_request_id;
    MessageType sync_reply;
    int heartbit_interval_ms;
    uint64_t heartbit_generation;
    int fatal_error;
} Controller;

typedef struct {
    char* line;
    size_t length;
    size_t capacity;
} InputBuffer;

void collect_finished_workers(Controller* controller);
void print_request_result(const Request* request, MessageType reply, const Packet* packet);
int check_deadlines(Controller* controller);
int poll_events(Controller* controller, int watch_stdin, int timeout);
MessageType send_request_and_wait(Controller* controller, void* socket, Message message);
int is_available(Controller* controller, size_t position);
void wait_for_pending_requests(Controller* controller);
void start_heartbit(Controller* controller, int interval);
size_t find_node_position(const Controller* controller, int id);
void stop_worker(const Controller* controller, Node node);
void create_node(Controller* controller, int id);
void remove_node(Controller* controller, int id);
int read_commands(Controller* controller, InputBuffer* input);
