#include "controller.h"

#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

int main(int argc, char* argv[]) {
    if (argc != 1) {
        fprintf(stderr, "Usage: %s\n", argv[0]);
        return 1;
    }

    if (!install_signal_handlers()) {
        return 1;
    }

    char directory[] = "/tmp/lab678-XXXXXX";

    if (mkdtemp(directory) == NULL) {
        perror("mkdtemp");
        return 1;
    }

    Controller controller = {.directory = directory, .context = zmq_ctx_new()};
    InputBuffer input = {0};

    if (controller.context == NULL) {
        fprintf(stderr, "Error: Cannot initialize controller\n");
        controller.fatal_error = 1;
    } else {
        controller.inbox = open_ipc_socket(controller.context, directory, 0, ZMQ_PULL);

        if (controller.inbox == NULL) {
            perror("ZeroMQ");
            controller.fatal_error = 1;
        }
    }

    int input_open = 1;
    int timeout = 0;

    while (input_open && !is_stop_requested() && !controller.fatal_error) {
        if (poll_events(&controller, 1, timeout) && !is_stop_requested()) {
            input_open = read_commands(&controller, &input);
        }

        collect_finished_workers(&controller);
        timeout = check_deadlines(&controller);
    }

    wait_for_pending_requests(&controller);

    for (size_t i = controller.count; i > 0; --i) {
        stop_worker(&controller, controller.nodes[i]);
    }

    while (controller.pending_requests != NULL) {
        Request* request = controller.pending_requests;
        controller.pending_requests = request->next;
        free(request);
    }

    free(controller.nodes);
    free(input.line);

    if (controller.inbox != NULL) {
        zmq_close(controller.inbox);
    }

    if (controller.context != NULL) {
        zmq_ctx_term(controller.context);
    }

    remove_ipc_endpoint(directory, 0);

    if (rmdir(directory) == -1) {
        perror("rmdir");
        controller.fatal_error = 1;
    }

    return controller.fatal_error;
}
