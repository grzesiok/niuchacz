/*
 * main.c
 * Core daemon entry point for the multi-process execution framework.
 * Orchestrated around Process Manager (psmgr), Work Manager (workmgr), and Shared IPC Queue.
 */

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <signal.h>
#include <libconfig.h>
#include <sys/types.h>
#include <ctype.h>

/* Modular project architecture headers */
#include "workmgr/workmgr.h"
#include "control/control.h"
#include "algorithms/telemetry/telemetry.h"
#include "algorithms/sizeparse.h"

/* Global atomic indicator tracking the primary daemon run loop lifecycle */
static volatile sig_atomic_t g_service_active = 1;

/* Signal callback intercepts OS termination requests cleanly */
static void i_main_signal_handler(int signo) {
    (void)signo;
    g_service_active = 0;
}

int main(int argc, char *argv[]) {
    /* 
     * FIX 1: Disable output stream buffering entirely for stdout.
     * Guarantees standard printf() strings hit journalctl immediately, 
     * preventing log losses when terminated via SIGKILL.
     */
    setvbuf(stdout, NULL, _IONBF, 0);

    config_t cfg;
    
    /* Required worker limits loaded from configuration */
    int min_workers = 0;
    int max_workers = 0;
    
    if (argc < 2) {
        fprintf(stderr, "FATAL: Configuration file argument path missing (argv).\n");
        return EXIT_FAILURE;
    }

    /* Initialize and read configuration layouts */
    config_init(&cfg);
    if (!config_read_file(&cfg, argv[1])) {
        fprintf(stderr, "FATAL: Configuration parsing failure at %s:%d - %s\n",
                config_error_file(&cfg), config_error_line(&cfg), config_error_text(&cfg));
        config_destroy(&cfg);
        return EXIT_FAILURE;
    }

    /* 
     * FIX 2: Set sa_flags to 0 instead of SA_RESTART.
     * Removing SA_RESTART prevents the kernel from auto-restarting blocked operations
     * (like pthread_cond_wait, sem_wait, sleep) when SIGTERM arrives, allowing the main loop to break.
     */
    struct sigaction sa = { .sa_handler = i_main_signal_handler, .sa_flags = 0 };
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGINT,  &sa, NULL);

    /* 1. Read layout properties from configuration */
    if (config_lookup_int(&cfg, "WORKERS.min_count", &min_workers) == CONFIG_FALSE) {
        fprintf(stderr, "FATAL: Required configuration WORKERS.min_count is missing.\n");
        config_destroy(&cfg);
        return EXIT_FAILURE;
    }
    if (config_lookup_int(&cfg, "WORKERS.max_count", &max_workers) == CONFIG_FALSE) {
        fprintf(stderr, "FATAL: Required configuration WORKERS.max_count is missing.\n");
        config_destroy(&cfg);
        return EXIT_FAILURE;
    }

    if (min_workers <= 0 || max_workers <= 0 || min_workers > max_workers) {
        fprintf(stderr, "FATAL: Invalid WORKERS layout parameters (min:%d, max:%d).\n",
                min_workers, max_workers);
        config_destroy(&cfg);
        return EXIT_FAILURE;
    }

    const size_t DEFAULT_RING = 512ULL * 1024ULL * 1024ULL;
    const size_t MIN_RING = 1ULL * 1024ULL * 1024ULL;
    const size_t MAX_RING = 4ULL * 1024ULL * 1024ULL * 1024ULL;

    size_t ring_buffer_bytes = DEFAULT_RING;
    const char *ring_str = NULL;
    int tmp_int = 0;
    int ok = 0;

    if (config_lookup_string(&cfg, "niuchacz.ring_buffer", &ring_str) == CONFIG_TRUE && ring_str != NULL) {
        size_t parsed = parse_size_string(ring_str, &ok);
        if (ok && parsed > 0) ring_buffer_bytes = parsed;
        else fprintf(stderr, "[MAIN][WARN] Invalid niuchacz.ring_buffer value '%s', using default.\n", ring_str);
    } else if (config_lookup_int(&cfg, "niuchacz.ring_buffer_bytes", &tmp_int) == CONFIG_TRUE && tmp_int > 0) {
        ring_buffer_bytes = (size_t)tmp_int;
    } else if (config_lookup_int(&cfg, "niuchacz.ring_buffer_mb", &tmp_int) == CONFIG_TRUE && tmp_int > 0) {
        ring_buffer_bytes = (size_t)tmp_int * 1024ULL * 1024ULL;
    }

    if (ring_buffer_bytes < MIN_RING) ring_buffer_bytes = MIN_RING;
    if (ring_buffer_bytes > MAX_RING) ring_buffer_bytes = MAX_RING;

    printf("[MAIN] Using ring buffer size: %zu bytes\n", ring_buffer_bytes);

    /* 2. Start global shared utility blocks (Telemetry, etc.) */
    if (telemetry_mgr_start() != 0) {
        fprintf(stderr, "FATAL: Critical system initialization failure on telemetry setups.\n");
        config_destroy(&cfg);
        return EXIT_FAILURE;
    }

    /* 3. Initialize low-level sub-systems (Process Manager and Work Manager) */
    /* Ring buffer and process supervisor are owned and initialized by workmgr. */
    if (workmgr_init(ring_buffer_bytes, min_workers, max_workers) != WORKMGR_SUCCESS) {
        fprintf(stderr, "FATAL: Core work manager initialization failed.\n");
        goto __service_shutdown;
    }

    if (control_start(CONTROL_DEFAULT_SOCKET) != CONTROL_SUCCESS) {
        fprintf(stderr, "FATAL: Control socket initialization failed.\n");
        goto __service_shutdown;
    }

    /* 6. Core service monitoring run loop */
    printf("[MAIN] Service loop transition into active running state finalized successfully.\n");
    
    while (g_service_active) {
        workmgr_periodic_check();
        control_periodic_check();
        /* Yield thread context safely to reduce processor spin loads */
        usleep(250000); 
    }

    /* 7. Graceful teardown phase */
    printf("[MAIN] Shutdown signal received. Commencing orderly execution termination...\n");

__service_shutdown:
    /* Work manager owns process supervision and shared ring-buffer cleanup. */

    /* Free local component infrastructure assets */
    printf("[MAIN] Stopping control socket...\n");
    control_stop();
    printf("[MAIN] Stopping work manager...\n");
    workmgr_destroy();
    printf("[MAIN] Stopping telemetry...\n");
    telemetry_mgr_stop();
    printf("[MAIN] Telemetry stopped.\n");
    config_destroy(&cfg);

    printf("[MAIN] Service execution cleanup sequence finalized successfully. Done.\n");
    return EXIT_SUCCESS;
}