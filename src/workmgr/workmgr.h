/*
 * workmgr.h
 * Work Manager Interface (ANSI C)
 * Bridges dynamic execution logic with the process supervisor (psmgr).
 */

#ifndef WORKMGR_H
#define WORKMGR_H

#include <stddef.h>
#include <stdint.h>
#include "algorithms/queue/queue.h"

#define WORKMGR_SUCCESS 0
#define WORKMGR_ERROR  -1

#define WORKMGR_MESSAGE_MAGIC 0x4E57434D /* "NWCM" */
#define WORKMGR_WORK_NAME_MAX 64

/* Queued command envelope. Payload follows this structure in the queue entry. */
typedef struct {
    uint32_t magic;
    uint32_t payload_size;
    char work_type_name[WORKMGR_WORK_NAME_MAX];
} WorkMessageHeader_t;

/* A registered command processor. It is executed by a queue consumer child. */
typedef int (*WorkProcess_fn)(const void *payload, size_t payload_size);

typedef struct {
    const char *work_type_name;
    WorkProcess_fn work_process;
} WorkDescriptor_t;

typedef struct {
    size_t ring_buffer_bytes;
    int min_consumers;
    int max_consumers;
    int active_consumers;
    size_t registered_work_count;
} WorkManagerSnapshot_t;

/* Runtime context used by internal consumer processes. */
typedef struct {
    queue_t *pipeline;
    void *custom_config;
} WorkContext_t;

int workmgr_init(size_t ring_buffer_bytes, int min_count, int max_count);

/* Register a named command that consumers can dispatch. */
int workmgr_register_work(const WorkDescriptor_t *work);

/* Start the configured minimum pool of generic consumers. */
int workmgr_start_consumers(void);

/* Reap workers and update process health state. */
void workmgr_periodic_check(void);

/* Enqueue a command for consumption. The payload is copied into the queue. */
int workmgr_enqueue_work(const char *work_type_name,
                         const void *payload, size_t payload_size);

/* Stop all workers and release the work manager, queue, and process supervisor. */
void workmgr_destroy(void);

int workmgr_snapshot(WorkManagerSnapshot_t *snapshot);

#endif /* WORKMGR_H */