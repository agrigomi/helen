#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <string.h>
#include <errno.h>
#include "trace.h"

/**
 * h2_handler - HTTP/2 specialized handler
 *
 * This process is executed via execv from the main http dispatcher.
 * It inherits the socket descriptor (usually on STDIN_FILENO/STDOUT_FILENO).
 */

int main(int argc, char *argv[]) {
    // We assume the dispatcher might have passed the socket via stdin/stdout
    // or as a command line argument. Let's log our start.

    LOG_INF("h2_handler: Starting HTTP/2 handler (pid: %d)\n", getpid());

    // For debugging, print arguments
    for (int i = 0; i < argc; i++) {
        TRACE("arg[%d]: %s\n", i, argv[i]);
    }

    // Check if we have a valid socket.
    // If it was dup2'd by the parent, it's STDIN_FILENO.
    if (isatty(STDIN_FILENO)) {
        LOG_WRN("h2_handler: stdin is a TTY, might not be a socket.\n");
    }

    // TODO: Initialize HTTP/2 state machine
    // TODO: Initialize SSL if required (or handle cleartext)

    LOG_INF("h2_handler: Waiting for H2 frames...\n");

    // Placeholder loop
    while (true) {
        // Here will be the logic to read and multiplex H2 frames
        sleep(10);
        break;
    }

    LOG_INF("h2_handler: Terminating.\n");
    return 0;
}
