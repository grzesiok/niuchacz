#include <check.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#include "telemetry.h"
#include "algorithms/queue/queue.h"

START_TEST(test_telemetry_lifecycle)
{
    ck_assert_int_eq(telemetry_mgr_start(), 0);
    
    telemetry_list_t *list = telemetry_list_create("test_pool");
    ck_assert_ptr_nonnull(list);
    
    telemetry_mgr_stop();
}
END_TEST

START_TEST(test_telemetry_operations)
{
    ck_assert_int_eq(telemetry_mgr_start(), 0);
    telemetry_list_t *list = telemetry_list_create("kernel_metrics");
    ck_assert_ptr_nonnull(list);
    
    telemetry_entry_t metric_counter;
    telemetry_entry_t metric_gauge;
    telemetry_entry_t metric_inc;

    ck_assert_int_eq(telemetry_alloc(list, "stat.counter", TELEMETRY_TYPE_COUNTER, &metric_counter), 0);
    ck_assert_int_eq(telemetry_alloc(list, "stat.gauge", TELEMETRY_TYPE_GAUGE, &metric_gauge), 0);
    ck_assert_int_eq(telemetry_alloc(list, "stat.inc", TELEMETRY_TYPE_INCREMENT, &metric_inc), 0);

    /* Counter semantics: total accumulates each delta. */
    telemetry_update(&metric_counter, 10);
    telemetry_update(&metric_counter, 15);
    ck_assert_uint_eq(telemetry_get_value(&metric_counter), 25ULL);

    /* Gauge semantics: current value is rewritten to the latest observed state. */
    telemetry_update(&metric_gauge, 100);
    telemetry_update(&metric_gauge, 200);
    ck_assert_uint_eq(telemetry_get_value(&metric_gauge), 200ULL);

    /* Increment semantics: each call adds exactly one step, ignoring the supplied value. */
    telemetry_update(&metric_inc, 1000);
    telemetry_update(&metric_inc, 7);
    ck_assert_uint_eq(telemetry_get_value(&metric_inc), 2ULL);
    
    telemetry_mgr_stop();
}
END_TEST

START_TEST(test_telemetry_unix_socket_stats)
{
    ck_assert_int_eq(telemetry_mgr_start(), 0);
    ck_assert_int_eq(telemetry_start_socket("/tmp/telemetry-test.sock"), 0);

    telemetry_list_t *list = telemetry_list_create("test_socket_metrics");
    ck_assert_ptr_nonnull(list);

    telemetry_entry_t metric;
    ck_assert_int_eq(telemetry_alloc(list, "socket.items", TELEMETRY_TYPE_COUNTER, &metric), 0);
    telemetry_update(&metric, 123);

    queue_t *q = queue_create(1024);
    ck_assert_ptr_nonnull(q);
    ck_assert_int_eq(queue_producer_new(q), true);
    ck_assert_int_eq(queue_consumer_new(q), true);

    const char *msg = "queue telemetry status";
    ck_assert_int_eq(queue_write(q, msg, strlen(msg) + 1, NULL), (int)(strlen(msg) + 1));

    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    ck_assert_int_ne(fd, -1);
    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    snprintf(addr.sun_path, sizeof(addr.sun_path), "/tmp/telemetry-test.sock");
    ck_assert_int_eq(connect(fd, (struct sockaddr *)&addr, sizeof(addr)), 0);

    char buffer[1024];
    ssize_t n = recv(fd, buffer, sizeof(buffer) - 1, 0);
    ck_assert_int_gt(n, 0);
    buffer[n] = '\0';
    ck_assert_ptr_nonnull(strstr(buffer, "socket.items"));
    ck_assert_ptr_nonnull(strstr(buffer, "queue.entries_current"));

    queue_consumer_free(q);
    queue_producer_free(q);
    queue_destroy(q);
    close(fd);
    telemetry_stop_socket();
    telemetry_mgr_stop();
    unlink("/tmp/telemetry-test.sock");
}
END_TEST

Suite *telemetry_suite(void)
{
    Suite *s = suite_create("Telemetry_Core_Suite");
    TCase *tc_core = tcase_create("Core_Tests");

    tcase_add_test(tc_core, test_telemetry_lifecycle);
    tcase_add_test(tc_core, test_telemetry_operations);
    tcase_add_test(tc_core, test_telemetry_unix_socket_stats);
    
    suite_add_tcase(s, tc_core);
    return s;
}

int main(void)
{
    setenv("NIUCHACZ_TELEMETRY_SOCKET", "/tmp/niuchacz-telemetry-test-default.sock", 1);

    int number_failed;
    Suite *s = telemetry_suite();
    SRunner *sr = srunner_create(s);

    srunner_run_all(sr, CK_NORMAL);
    number_failed = srunner_ntests_failed(sr);
    srunner_free(sr);

    return (number_failed == 0) ? EXIT_SUCCESS : EXIT_FAILURE;
}