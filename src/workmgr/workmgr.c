/*
 * workmgr.c
 * Work Manager Implementation (ANSI C)
 */

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "algorithms/telemetry/telemetry.h"
#include "algorithms/queue/queue.h"
#include "workmgr.h"
#include "psmgr/psmgr.h"
#include "workmgr/work/no_op.h"

#define WORKMGR_MAX_REGISTERED_WORKS 64

typedef struct ContextNode {
    WorkContext_t *context;
    struct ContextNode *next;
} ContextNode_t;

static ContextNode_t *g_context_list_head = NULL;
static queue_t *g_pipeline = NULL;
static WorkDescriptor_t g_work_registry[WORKMGR_MAX_REGISTERED_WORKS];
static size_t g_registered_work_count = 0;
static int g_min_consumers = 0;
static int g_max_consumers = 0;
static int g_active_consumers = 0;
static int g_shutting_down = 0;
static size_t g_ring_buffer_bytes = 0;

static telemetry_list_t *g_workmgr_telemetry = NULL;
static telemetry_entry_t g_workmgr_total_work_types;
static telemetry_entry_t g_workmgr_active_workers;
static telemetry_entry_t g_workmgr_total_spawned;

static void i_workmgr_telemetry_init(void) {
    if (g_workmgr_telemetry != NULL) return;
    g_workmgr_telemetry = telemetry_list_create("workmgr.status");
    if (g_workmgr_telemetry == NULL) return;

    telemetry_alloc(g_workmgr_telemetry, "workmgr.total_work_types", TELEMETRY_TYPE_COUNTER, &g_workmgr_total_work_types);
    telemetry_alloc(g_workmgr_telemetry, "workmgr.active_workers", TELEMETRY_TYPE_GAUGE, &g_workmgr_active_workers);
    telemetry_alloc(g_workmgr_telemetry, "workmgr.total_spawned", TELEMETRY_TYPE_COUNTER, &g_workmgr_total_spawned);
}

/* Find a registered command processor. */
static WorkDescriptor_t *i_workmgr_find_work(const char *work_type_name) {
    if (!work_type_name) return NULL;

    for (size_t i = 0; i < g_registered_work_count; i++) {
        if (strcmp(g_work_registry[i].work_type_name, work_type_name) == 0)
            return &g_work_registry[i];
    }
    return NULL;
}

typedef struct {
    WorkContext_t *work_ctx;
} ConsumerExecutionPayload_t;

static void i_workmgr_consumer_setup(void *raw_ctx) {
    WorkContext_t *ctx = (WorkContext_t *)raw_ctx;
    if (!ctx || !ctx->pipeline) _exit(EXIT_FAILURE);
    queue_consumer_new(ctx->pipeline);
    printf("[WORKMGR][CONSUMER] Worker PID %d started and listening for commands.\n", getpid());
}

static void i_workmgr_consumer_run_loop(void *raw_ctx) {
    WorkContext_t *ctx = (WorkContext_t *)raw_ctx;

    while (1) {
        void *queued_entry = NULL;
        int entry_size = queue_read(ctx->pipeline, &queued_entry, NULL);

        if (entry_size == QUEUE_RET_DESTROYING)
            break;
        if (entry_size < 0)
            continue;

        WorkMessageHeader_t *header = (WorkMessageHeader_t *)queued_entry;
        if ((size_t)entry_size >= sizeof(*header) &&
            header->magic == WORKMGR_MESSAGE_MAGIC &&
            header->payload_size == (uint32_t)(entry_size - (int)sizeof(*header))) {

            WorkDescriptor_t *work = i_workmgr_find_work(header->work_type_name);
            if (work && work->work_process) {
                const void *payload = header->payload_size
                    ? (const void *)((const unsigned char *)queued_entry + sizeof(*header))
                    : NULL;
                work->work_process(payload, header->payload_size);
            } else {
                fprintf(stderr, "[WORKMGR][CONSUMER] Unknown work command '%s'.\n", header->work_type_name);
            }
        } else {
            fprintf(stderr, "[WORKMGR][CONSUMER] Rejected malformed queued command.\n");
        }

        free(queued_entry);
    }
}

static void i_workmgr_consumer_teardown(void *raw_ctx) {
    WorkContext_t *ctx = (WorkContext_t *)raw_ctx;
    if (ctx && ctx->pipeline)
        queue_consumer_free(ctx->pipeline);
}

static void i_workmgr_consumer_gate(void *raw_payload) {
    ConsumerExecutionPayload_t *payload = (ConsumerExecutionPayload_t *)raw_payload;
    if (!payload || !payload->work_ctx)
        _exit(EXIT_FAILURE);

    i_workmgr_consumer_setup(payload->work_ctx);
    i_workmgr_consumer_run_loop(payload->work_ctx);
    i_workmgr_consumer_teardown(payload->work_ctx);
}

int workmgr_init(size_t ring_buffer_bytes, int min_count, int max_count) {
    if (ring_buffer_bytes == 0 || min_count <= 0 || max_count <= 0 || min_count > max_count)
        return WORKMGR_ERROR;

    i_workmgr_telemetry_init();
    telemetry_update(&g_workmgr_total_work_types, 0);
    telemetry_update(&g_workmgr_active_workers, 0);
    telemetry_update(&g_workmgr_total_spawned, 0);

    g_context_list_head = NULL;
    g_registered_work_count = 0;
    g_min_consumers = min_count;
    g_max_consumers = max_count;
    g_active_consumers = 0;
    g_shutting_down = 0;
    g_pipeline = NULL;
    g_ring_buffer_bytes = ring_buffer_bytes;
    memset(g_work_registry, 0, sizeof(g_work_registry));

    if (psmgr_init(32) != PSMGR_SUCCESS)
        return WORKMGR_ERROR;

    g_pipeline = queue_create(ring_buffer_bytes);
    if (!g_pipeline) {
        psmgr_destroy();
        return WORKMGR_ERROR;
    }

    /* Register the built-in NO_OP work */
    if (workmgr_register_work(&no_op_work) != WORKMGR_SUCCESS) {
        queue_destroy(g_pipeline);
        g_pipeline = NULL;
        psmgr_destroy();
        return WORKMGR_ERROR;
    }

    if (workmgr_start_consumers() != WORKMGR_SUCCESS) {
        queue_destroy(g_pipeline);
        g_pipeline = NULL;
        psmgr_stop_all_workers();
        psmgr_destroy();
        return WORKMGR_ERROR;
    }

    return WORKMGR_SUCCESS;
}

int workmgr_register_work(const WorkDescriptor_t *work) {
    if (!work || !work->work_type_name || work->work_type_name[0] == '\0' || !work->work_process)
        return WORKMGR_ERROR;

    if (i_workmgr_find_work(work->work_type_name) != NULL)
        return WORKMGR_ERROR;

    if (g_registered_work_count >= WORKMGR_MAX_REGISTERED_WORKS)
        return WORKMGR_ERROR;

    g_work_registry[g_registered_work_count++] = *work;
    telemetry_update(&g_workmgr_total_work_types, g_registered_work_count);
    return WORKMGR_SUCCESS;
}

int workmgr_start_consumers(void) {
    if (g_shutting_down || !g_pipeline)
        return WORKMGR_ERROR;

    for (int i = 0; i < g_min_consumers; i++) {
        WorkContext_t *ctx = (WorkContext_t *)calloc(1, sizeof(*ctx));
        ConsumerExecutionPayload_t *payload = (ConsumerExecutionPayload_t *)malloc(sizeof(*payload));
        if (!ctx || !payload) {
            free(ctx);
            free(payload);
            return WORKMGR_ERROR;
        }

        ctx->pipeline = g_pipeline;
        ctx->custom_config = NULL;
        payload->work_ctx = ctx;

        ContextNode_t *node = (ContextNode_t *)malloc(sizeof(*node));
        if (node) {
            node->context = ctx;
            node->next = g_context_list_head;
            g_context_list_head = node;
        }

        pid_t pid = psmgr_spawn_worker("QUEUE_CONSUMER", i_workmgr_consumer_gate, payload);
        free(payload);

        if (pid >= 0) {
            g_active_consumers++;
            telemetry_update(&g_workmgr_total_spawned, telemetry_get_value(&g_workmgr_total_spawned) + 1);
            telemetry_update(&g_workmgr_active_workers, g_active_consumers);
        } else {
            fprintf(stderr, "[WORKMGR][ERROR] Failed to start consumer %d.\n", i);
            return WORKMGR_ERROR;
        }
    }

    printf("[WORKMGR] Started %d of %d maximum queue consumers.\n", g_active_consumers, g_max_consumers);
    return WORKMGR_SUCCESS;
}

int workmgr_enqueue_work(const char *work_type_name,
                         const void *payload, size_t payload_size) {
    if (g_shutting_down || !g_pipeline || !work_type_name || work_type_name[0] == '\0')
        return WORKMGR_ERROR;

    if (i_workmgr_find_work(work_type_name) == NULL)
        return WORKMGR_ERROR;

    if (payload_size > 0 && payload == NULL)
        return WORKMGR_ERROR;

    WorkMessageHeader_t header;
    memset(&header, 0, sizeof(header));
    header.magic = WORKMGR_MESSAGE_MAGIC;
    header.payload_size = (uint32_t)payload_size;

    if (payload_size != (uint32_t)payload_size)
        return WORKMGR_ERROR;

    size_t name_size = strnlen(work_type_name, WORKMGR_WORK_NAME_MAX - 1);
    memcpy(header.work_type_name, work_type_name, name_size);
    header.work_type_name[name_size] = '\0';

    size_t entry_size = sizeof(header) + payload_size;
    if (entry_size < sizeof(header))
        return WORKMGR_ERROR;

    void *entry = malloc(entry_size);
    if (!entry)
        return WORKMGR_ERROR;

    memcpy(entry, &header, sizeof(header));
    if (payload_size > 0)
        memcpy((unsigned char *)entry + sizeof(header), payload, payload_size);

    int written = queue_write(g_pipeline, entry, entry_size, NULL);
    free(entry);

    return written == (int)entry_size ? WORKMGR_SUCCESS : written;
}

void workmgr_periodic_check(void) {
    psmgr_periodic_check();
}

void workmgr_destroy(void) {
    g_shutting_down = 1;

    if (g_pipeline)
        queue_shutdown(g_pipeline);

    psmgr_stop_all_workers();
    psmgr_destroy();

    if (g_pipeline) {
        queue_destroy(g_pipeline);
        g_pipeline = NULL;
    }

    ContextNode_t *current = g_context_list_head;
    while (current != NULL) {
        ContextNode_t *next_node = current->next;
        free(current->context);
        free(current);
        current = next_node;
    }
    g_context_list_head = NULL;
    g_registered_work_count = 0;
    g_active_consumers = 0;
    g_min_consumers = 0;
    g_max_consumers = 0;
    g_ring_buffer_bytes = 0;
    g_shutting_down = 0;
    printf("[WORKMGR] Execution engine tracking structures cleared successfully.\n");
}

int workmgr_snapshot(WorkManagerSnapshot_t *snapshot) {
    if (!snapshot)
        return WORKMGR_ERROR;

    snapshot->ring_buffer_bytes = g_ring_buffer_bytes;
    snapshot->min_consumers = g_min_consumers;
    snapshot->max_consumers = g_max_consumers;
    snapshot->active_consumers = g_active_consumers;
    snapshot->registered_work_count = g_registered_work_count;
    return WORKMGR_SUCCESS;
}
