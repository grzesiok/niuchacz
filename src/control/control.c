#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "control.h"
#include "psmgr/psmgr.h"
#include "workmgr/workmgr.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#define CONTROL_REQUEST_LIMIT 4096

static int g_control_fd = -1;
static char g_control_socket_path[sizeof(((struct sockaddr_un *)0)->sun_path)] = {0};

static void i_control_make_runtime_directory(const char *socket_path) {
    char directory[sizeof(g_control_socket_path)];
    const char *slash = strrchr(socket_path, '/');

    if (!slash || slash == socket_path)
        return;

    size_t directory_length = (size_t)(slash - socket_path);
    if (directory_length >= sizeof(directory))
        return;

    memcpy(directory, socket_path, directory_length);
    directory[directory_length] = '\0';

    if (mkdir(directory, 0750) < 0 && errno != EEXIST)
        fprintf(stderr, "[CONTROL][WARN] Failed to create runtime directory %s: %s\n",
                directory, strerror(errno));
}

int control_start(const char *socket_path) {
    if (!socket_path || socket_path[0] == '\0')
        return CONTROL_ERROR;

    if (strlen(socket_path) >= sizeof(g_control_socket_path)) {
        fprintf(stderr, "[CONTROL][ERROR] Control socket path is too long.\n");
        return CONTROL_ERROR;
    }

    if (g_control_fd >= 0)
        return CONTROL_SUCCESS;

    i_control_make_runtime_directory(socket_path);

    g_control_fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (g_control_fd < 0) {
        fprintf(stderr, "[CONTROL][ERROR] socket() failed: %s\n", strerror(errno));
        return CONTROL_ERROR;
    }

    int flags = fcntl(g_control_fd, F_GETFL, 0);
    if (flags >= 0)
        (void)fcntl(g_control_fd, F_SETFL, flags | O_NONBLOCK);

    struct sockaddr_un address;
    memset(&address, 0, sizeof(address));
    address.sun_family = AF_UNIX;

    if (snprintf(address.sun_path, sizeof(address.sun_path), "%s", socket_path) < 0 ||
        strlen(socket_path) >= sizeof(address.sun_path)) {
        fprintf(stderr, "[CONTROL][ERROR] Control socket path cannot be used.\n");
        close(g_control_fd);
        g_control_fd = -1;
        return CONTROL_ERROR;
    }

    if (unlink(socket_path) < 0 && errno != ENOENT)
        fprintf(stderr, "[CONTROL][WARN] Failed to remove stale socket %s: %s\n",
                socket_path, strerror(errno));

    if (bind(g_control_fd, (struct sockaddr *)&address, sizeof(address)) < 0) {
        fprintf(stderr, "[CONTROL][ERROR] bind(%s) failed: %s\n",
                socket_path, strerror(errno));
        close(g_control_fd);
        g_control_fd = -1;
        return CONTROL_ERROR;
    }

    if (chmod(socket_path, 0660) < 0)
        fprintf(stderr, "[CONTROL][WARN] Failed to set control socket permissions: %s\n",
                strerror(errno));

    if (listen(g_control_fd, 8) < 0) {
        fprintf(stderr, "[CONTROL][ERROR] listen() failed: %s\n", strerror(errno));
        close(g_control_fd);
        g_control_fd = -1;
        unlink(socket_path);
        return CONTROL_ERROR;
    }

    snprintf(g_control_socket_path, sizeof(g_control_socket_path), "%s", socket_path);
    printf("[CONTROL] Listening on %s\n", g_control_socket_path);
    return CONTROL_SUCCESS;
}

static void i_control_write_response(int client_fd, const char *response) {
    size_t remaining = strlen(response);
    const char *cursor = response;

    while (remaining > 0) {
        ssize_t sent = send(client_fd, cursor, remaining, MSG_NOSIGNAL);
        if (sent < 0) {
            if (errno == EINTR)
                continue;
            break;
        }
        if (sent == 0)
            break;
        cursor += sent;
        remaining -= (size_t)sent;
    }
}

static void i_control_format_status(char *response, size_t response_size);
static void i_control_format_workers(char *response, size_t response_size);
static void i_control_format_workmgr(char *response, size_t response_size);

static void i_control_handle_client(int client_fd) {
    int flags = fcntl(client_fd, F_GETFL, 0);
    if (flags >= 0)
        (void)fcntl(client_fd, F_SETFL, flags | O_NONBLOCK);

    char request[CONTROL_REQUEST_LIMIT + 1];
    ssize_t received = 0;

    while (received < (ssize_t)sizeof(request) - 1) {
        ssize_t count = recv(client_fd, request + received,
                             sizeof(request) - 1 - (size_t)received, 0);
        if (count > 0) {
            received += count;
            if (memchr(request, '\n', (size_t)received) != NULL)
                break;
            continue;
        }
        if (count < 0 && errno == EINTR)
            continue;
        break;
    }

    if (received <= 0) {
        close(client_fd);
        return;
    }

    if (received >= (ssize_t)CONTROL_REQUEST_LIMIT) {
        i_control_write_response(client_fd,
                                 "ERROR=INVALID_ARGUMENT\nMESSAGE=request too long\n");
        close(client_fd);
        return;
    }

    request[received] = '\0';

    char *end = request + received;
    while (end > request) {
        char last = end[-1];
        if (last != '\r' && last != '\n' && last != ' ' && last != '\t')
            break;
        end--;
    }
    *end = '\0';

    char response[8192];

    if (strcmp(request, "ping") == 0)
        i_control_write_response(client_fd, "OK\nPONG\n");
    else if (strcmp(request, "status") == 0) {
        i_control_format_status(response, sizeof(response));
        i_control_write_response(client_fd, response);
    } else if (strcmp(request, "workers") == 0 || strcmp(request, "workers list") == 0) {
        i_control_format_workers(response, sizeof(response));
        i_control_write_response(client_fd, response);
    } else if (strcmp(request, "workmgr") == 0) {
        i_control_format_workmgr(response, sizeof(response));
        i_control_write_response(client_fd, response);
    } else
        i_control_write_response(client_fd,
                                 "ERROR=UNKNOWN_COMMAND\nMESSAGE=unknown control command\n");

    close(client_fd);
}

void control_periodic_check(void) {
    if (g_control_fd < 0)
        return;

    while (1) {
        int client_fd = accept(g_control_fd, NULL, NULL);
        if (client_fd >= 0) {
            i_control_handle_client(client_fd);
            continue;
        }

        if (errno == EINTR)
            continue;
        if (errno == EAGAIN || errno == EWOULDBLOCK)
            break;

        fprintf(stderr, "[CONTROL][WARN] accept() failed: %s\n", strerror(errno));
        break;
    }
}

void control_stop(void) {
    if (g_control_fd >= 0) {
        close(g_control_fd);
        g_control_fd = -1;
    }

    if (g_control_socket_path[0] != '\0') {
        if (unlink(g_control_socket_path) < 0 && errno != ENOENT)
            fprintf(stderr, "[CONTROL][WARN] Failed to remove control socket %s: %s\n",
                    g_control_socket_path, strerror(errno));
        g_control_socket_path[0] = '\0';
    }
}

static void i_control_format_status(char *response, size_t response_size) {
    WorkManagerSnapshot_t work;
    ProcessManagerSnapshot_t processes;

    memset(&work, 0, sizeof(work));
    memset(&processes, 0, sizeof(processes));

    workmgr_snapshot(&work);
    psmgr_snapshot(&processes);

    int telemetry_available = access("/run/niuchacz/telemetry.sock", F_OK) == 0;

    snprintf(response, response_size,
             "OK\n"
             "daemon.state=running\n"
             "daemon.pid=%ld\n"
             "workers.active=%zu\n"
             "workers.minimum=%d\n"
             "workers.maximum=%d\n"
             "work_types.registered=%zu\n"
             "ring_buffer.bytes=%zu\n"
             "telemetry.available=%s\n",
             (long)getpid(), processes.item_count,
             work.min_consumers, work.max_consumers,
             work.registered_work_count, work.ring_buffer_bytes,
             telemetry_available ? "yes" : "no");

    psmgr_snapshot_free(&processes);
}

static void i_control_format_workers(char *response, size_t response_size) {
    ProcessManagerSnapshot_t processes;
    memset(&processes, 0, sizeof(processes));

    if (psmgr_snapshot(&processes) != PSMGR_SUCCESS) {
        snprintf(response, response_size,
                 "ERROR=INTERNAL_ERROR\nMESSAGE=failed to read process snapshot\n");
        return;
    }

    size_t used = 0;
    int written = snprintf(response + used, response_size - used,
                           "OK\nPID NAME STATE\n");
    if (written > 0)
        used += (size_t)written;

    for (size_t i = 0; i < processes.item_count && used < response_size; i++) {
        written = snprintf(response + used, response_size - used,
                           "%ld %s ACTIVE\n",
                           (long)processes.items[i].pid,
                           processes.items[i].name);
        if (written < 0)
            break;
        used += (size_t)written;
    }

    if (used < response_size) {
        snprintf(response + used, response_size - used,
                 "active=%zu\nmaximum_slots=%zu\n",
                 processes.item_count, processes.capacity);
    }

    psmgr_snapshot_free(&processes);
}

static void i_control_format_workmgr(char *response, size_t response_size) {
    WorkManagerSnapshot_t work;
    memset(&work, 0, sizeof(work));

    if (workmgr_snapshot(&work) != WORKMGR_SUCCESS) {
        snprintf(response, response_size,
                 "ERROR=INTERNAL_ERROR\nMESSAGE=failed to read work manager snapshot\n");
        return;
    }

    snprintf(response, response_size,
             "OK\n"
             "ring_buffer.bytes=%zu\n"
             "workers.minimum=%d\n"
             "workers.maximum=%d\n"
             "workers.active=%d\n"
             "registered_work_types=%zu\n",
             work.ring_buffer_bytes,
             work.min_consumers,
             work.max_consumers,
             work.active_consumers,
             work.registered_work_count);
}
