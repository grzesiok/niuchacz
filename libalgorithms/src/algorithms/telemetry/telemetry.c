#include "telemetry.h"
#include "ext/art/art.h"
#include "algorithms/dlist/dlist.h"
#include <stdlib.h>
#include <string.h>
#include <inttypes.h>
#include <stdio.h>
#include <pthread.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#include <errno.h>

struct telemetry_list_t {
    char *name;
    art_tree tree;
};

typedef struct {
    dlist_t *manager_list;
    int socket_fd;
    char socket_path[256];
    pthread_t socket_thread;
    volatile int socket_running;
} telemetry_mgr_t;

typedef struct {
    char *buf;
    size_t buf_size;
    size_t *used;
    int *first;
} telemetry_emit_ctx_t;

#define TELEMETRY_DEFAULT_SOCKET "/tmp/niuchacz-monitor.sock"

static telemetry_mgr_t g_telemetry_mgr = { .manager_list = NULL, .socket_fd = -1, .socket_path = {0}, .socket_thread = 0, .socket_running = 0 };

// ====================================================================
// INTERNAL API: ITERATION TREE CALLBACKS AND HELPERS
// ====================================================================

static int i_telemetry_append_json_entry(char *buf, size_t buf_size, size_t *used, int *first,
                                        const unsigned char *key, uint32_t key_len, uint64_t value)
{
    if (buf == NULL || used == NULL || first == NULL) return -1;
    if (!*first) {
        int written = snprintf(buf + *used, buf_size - *used, ", ");
        if (written < 0 || (size_t)written >= buf_size - *used) return -1;
        *used += (size_t)written;
    }

    int written = snprintf(buf + *used, buf_size - *used,
                          "{\"key\": \"%.*s\", \"value\": %" PRIu64 "}",
                          (int)key_len, key, value);
    if (written < 0 || (size_t)written >= buf_size - *used) return -1;
    *used += (size_t)written;
    *first = 0;
    return 0;
}

static int i_telemetry_emit_list_values(void *data, const unsigned char *key, uint32_t key_len, void *value)
{
    telemetry_emit_ctx_t *ctx = (telemetry_emit_ctx_t *)data;

    telemetry_entry_t *entry = (telemetry_entry_t *)value;
    if (entry == NULL) return 0;
    return i_telemetry_append_json_entry(ctx->buf, ctx->buf_size, ctx->used, ctx->first,
                                         key, key_len, telemetry_get_value(entry));
}

static void i_telemetry_emit_snapshot(char *out, size_t out_size)
{
    if (!g_telemetry_mgr.manager_list || out == NULL || out_size == 0) {
        snprintf(out, out_size, "{\n  \"metrics\": []\n}\n");
        return;
    }

    char tmp[4096];
    size_t used = 0;
    int wrote = 0;
    dlist_query_t *pquery = (dlist_query_t*)tmp;
    size_t required_size = sizeof(tmp);

    if (!dlist_query(g_telemetry_mgr.manager_list, pquery, &required_size)) {
        snprintf(out, out_size, "{\n  \"metrics\": []\n}\n");
        return;
    }

    used += snprintf(out + used, out_size - used, "{\n  \"metrics\": [\n");
    while (!dlist_query_is_end(pquery)) {
        telemetry_list_t *list = (telemetry_list_t *)pquery->p_user_data;
        if (list != NULL && list->name != NULL) {
            char list_buf[2048];
            size_t list_len = 0;
            int first = 1;
            telemetry_emit_ctx_t ctx = { list_buf, sizeof(list_buf), &list_len, &first };

            list_len += snprintf(list_buf + list_len, sizeof(list_buf) - list_len,
                                 "    {\"list\": \"%s\", \"entries\": [", list->name);

            if (art_iter((art_tree*)&list->tree, i_telemetry_emit_list_values, &ctx) != 0) {
                list_len += snprintf(list_buf + list_len, sizeof(list_buf) - list_len, "]}");
                if (wrote++) { used += snprintf(out + used, out_size - used, ",\n"); }
                used += snprintf(out + used, out_size - used, "%s", list_buf);
                pquery = dlist_query_next(pquery);
                continue;
            }

            list_len += snprintf(list_buf + list_len, sizeof(list_buf) - list_len, "]}");
            if (wrote++) { used += snprintf(out + used, out_size - used, ",\n"); }
            used += snprintf(out + used, out_size - used, "%s", list_buf);
        }
        pquery = dlist_query_next(pquery);
    }
    used += snprintf(out + used, out_size - used, "\n  ]\n}\n");
}

static void *i_telemetry_socket_thread(void *arg)
{
    (void)arg;
    int client_fd;
    char payload[4096];

    while (g_telemetry_mgr.socket_running) {
        if (g_telemetry_mgr.socket_fd < 0) {
            usleep(200000);
            continue;
        }

        client_fd = accept(g_telemetry_mgr.socket_fd, NULL, NULL);
        if (client_fd < 0) {
            if (errno == EINTR) continue;
            usleep(200000);
            continue;
        }

        i_telemetry_emit_snapshot(payload, sizeof(payload));
        send(client_fd, payload, strlen(payload), 0);
        shutdown(client_fd, SHUT_RDWR);
        close(client_fd);
    }

    return NULL;
}

// ====================================================================
// EXTERNAL API: SERVICE SINGLETON LIFECYCLES
// ====================================================================

int telemetry_mgr_start(void) {
    g_telemetry_mgr.manager_list = (dlist_t*)dlist_alloc();
    if (g_telemetry_mgr.manager_list == NULL) {
        return -1;
    }

    fprintf(stderr, "[TELEMETRY] telemetry_mgr_start: initializing manager, socket=%s\n", TELEMETRY_DEFAULT_SOCKET);
    return telemetry_start_socket(TELEMETRY_DEFAULT_SOCKET);
}

void telemetry_mgr_stop(void) {
    fprintf(stderr, "[TELEMETRY] telemetry_mgr_stop: shutting down manager\n");
    telemetry_stop_socket();
    if (g_telemetry_mgr.manager_list != NULL) {
        dlist_free_deleted_entries(g_telemetry_mgr.manager_list);
        dlist_free(g_telemetry_mgr.manager_list);
        g_telemetry_mgr.manager_list = NULL;
    }
}

int telemetry_start_socket(const char *sock_path)
{
    if (!sock_path || sock_path[0] == '\0') return -1;

    if (g_telemetry_mgr.socket_running && g_telemetry_mgr.socket_path[0] != '\0' &&
        strcmp(sock_path, g_telemetry_mgr.socket_path) == 0) {
        return 0;
    }

    if (g_telemetry_mgr.socket_running) {
        telemetry_stop_socket();
    }

    g_telemetry_mgr.socket_fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (g_telemetry_mgr.socket_fd < 0) {
        fprintf(stderr, "[TELEMETRY] telemetry_start_socket: socket() failed: %s\n", strerror(errno));
        return -1;
    }

    unlink(sock_path);
    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    snprintf(addr.sun_path, sizeof(addr.sun_path), "%s", sock_path);

    if (bind(g_telemetry_mgr.socket_fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        fprintf(stderr, "[TELEMETRY] telemetry_start_socket: bind(%s) failed: %s\n", sock_path, strerror(errno));
        close(g_telemetry_mgr.socket_fd);
        g_telemetry_mgr.socket_fd = -1;
        return -1;
    }

    if (listen(g_telemetry_mgr.socket_fd, 8) < 0) {
        fprintf(stderr, "[TELEMETRY] telemetry_start_socket: listen() failed: %s\n", strerror(errno));
        close(g_telemetry_mgr.socket_fd);
        g_telemetry_mgr.socket_fd = -1;
        return -1;
    }

    snprintf(g_telemetry_mgr.socket_path, sizeof(g_telemetry_mgr.socket_path), "%s", sock_path);
    g_telemetry_mgr.socket_running = 1;
    fprintf(stderr, "[TELEMETRY] telemetry_start_socket: listening on %s (fd=%d)\n", g_telemetry_mgr.socket_path, g_telemetry_mgr.socket_fd);
    return pthread_create(&g_telemetry_mgr.socket_thread, NULL, i_telemetry_socket_thread, NULL) == 0 ? 0 : -1;
}

void telemetry_stop_socket(void)
{
    g_telemetry_mgr.socket_running = 0;
    if (g_telemetry_mgr.socket_fd >= 0) {
        fprintf(stderr, "[TELEMETRY] telemetry_stop_socket: closing socket fd=%d\n", g_telemetry_mgr.socket_fd);
        shutdown(g_telemetry_mgr.socket_fd, SHUT_RDWR);
        close(g_telemetry_mgr.socket_fd);
        g_telemetry_mgr.socket_fd = -1;
    }
    if (g_telemetry_mgr.socket_path[0] != '\0') {
        if (unlink(g_telemetry_mgr.socket_path) != 0) {
            fprintf(stderr, "[TELEMETRY] telemetry_stop_socket: unlink(%s) failed: %s\n", g_telemetry_mgr.socket_path, strerror(errno));
        } else {
            fprintf(stderr, "[TELEMETRY] telemetry_stop_socket: removed socket file %s\n", g_telemetry_mgr.socket_path);
        }
        g_telemetry_mgr.socket_path[0] = '\0';
    }
    if (g_telemetry_mgr.socket_thread) {
        pthread_join(g_telemetry_mgr.socket_thread, NULL);
        g_telemetry_mgr.socket_thread = 0;
    }
}

// ====================================================================
// EXTERNAL API: FACTORIES AND METRICS ALLOCATORS
// ====================================================================

telemetry_list_t* telemetry_list_create(const char *list_name) {
    if (list_name == NULL || g_telemetry_mgr.manager_list == NULL) return NULL;

    size_t name_len = strlen(list_name);
    telemetry_list_t *tmp_list = (telemetry_list_t*)malloc(sizeof(telemetry_list_t) + name_len + 1);
    if (tmp_list == NULL) return NULL;
        
    tmp_list->name = (char*)((uintptr_t)tmp_list + sizeof(telemetry_list_t));
    strcpy(tmp_list->name, list_name);
    
    if (art_tree_init(&tmp_list->tree) != 0) {
        free(tmp_list);
        return NULL;
    }
    
    uint64_t routing_key = 0;
    memcpy(&routing_key, list_name, (name_len > 8) ? 8 : name_len);

    telemetry_list_t *bound_list = (telemetry_list_t*)dlist_add(g_telemetry_mgr.manager_list, routing_key, tmp_list, sizeof(telemetry_list_t) + name_len + 1);
    bound_list->name = (char*)((uintptr_t)bound_list + sizeof(telemetry_list_t));
    
    free(tmp_list);
    return bound_list;
}

void telemetry_list_destroy(telemetry_list_t *list) {
    if (list == NULL || g_telemetry_mgr.manager_list == NULL) return;
    dlist_del(g_telemetry_mgr.manager_list, list);
    art_tree_destroy(&list->tree);
    dlist_release(list);
}

int telemetry_alloc(telemetry_list_t *list, const char *name, telemetry_behavior_t flags, telemetry_entry_t *entry) {
    if (list == NULL || name == NULL || entry == NULL) return -1;

    entry->flags = flags;
    entry->value = 0;
    
    if (art_insert(&list->tree, (const unsigned char*)name, strlen(name), entry) == entry) {
        return -1;
    }
    return 0;
}

int telemetry_alloc_bulk(telemetry_list_t *list, const telemetry_bulk_init_t *stats_array, int stats_num) {
    if (list == NULL || stats_array == NULL) return -1;

    for (int i = 0; i < stats_num; i++) {
        int status = telemetry_alloc(list, stats_array[i].key, stats_array[i].flags, stats_array[i].ptr);
        if (status != 0) {
            return status;
        }
    }
    return 0;
}

void telemetry_free(telemetry_list_t *list, const char *name) {
    if (list && name) art_delete(&list->tree, (const unsigned char*)name, strlen(name));
}

telemetry_entry_t* telemetry_find(const telemetry_list_t *list, const char *name) {
    if (!list || !name) return NULL;
    return (telemetry_entry_t*)art_search((art_tree*)&list->tree, (const unsigned char*)name, strlen(name));
}

uint64_t telemetry_update(telemetry_entry_t *entry, uint64_t value) {
    if (entry == NULL) return 0;

    switch (entry->flags) {
        case TELEMETRY_TYPE_COUNTER:
            return __atomic_add_fetch(&entry->value, value, __ATOMIC_RELEASE);
        case TELEMETRY_TYPE_INCREMENT:
            return __atomic_add_fetch(&entry->value, 1ULL, __ATOMIC_RELEASE);
        case TELEMETRY_TYPE_GAUGE:
            __atomic_store_n(&entry->value, value, __ATOMIC_RELEASE);
            return value;
    }
    return 0;
}

uint64_t telemetry_get_value(const telemetry_entry_t *entry) {
    if (entry == NULL) return 0;
    return __atomic_load_n(&entry->value, __ATOMIC_ACQUIRE);
}