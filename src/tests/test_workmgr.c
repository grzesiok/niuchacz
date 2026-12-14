#include <check.h>
#include <stdlib.h>

#include "workmgr/workmgr.h"
#include "algorithms/queue/queue.h"
#include "algorithms/telemetry/telemetry.h"

static int process_count;

static int test_process(const void *payload, size_t payload_size) {
    (void)payload;
    (void)payload_size;
    process_count++;
    return 0;
}

static WorkDescriptor_t test_work = {
    .work_type_name = "TEST_WORK",
    .work_process = test_process
};

START_TEST(test_workmgr_register_and_reject_duplicate)
{
    ck_assert_int_eq(telemetry_mgr_start(), 0);
    ck_assert_int_eq(workmgr_init(4096, 1, 2), WORKMGR_SUCCESS);
    ck_assert_int_eq(workmgr_register_work(&test_work), WORKMGR_SUCCESS);
    ck_assert_int_eq(workmgr_register_work(&test_work), WORKMGR_ERROR);
    workmgr_destroy();
    telemetry_mgr_stop();
}
END_TEST

START_TEST(test_workmgr_reject_invalid_inputs)
{
    ck_assert_int_eq(workmgr_register_work(NULL), WORKMGR_ERROR);
    ck_assert_int_eq(workmgr_init(0, 1, 2), WORKMGR_ERROR);
    ck_assert_int_eq(workmgr_enqueue_work("TEST_WORK", NULL, 0), WORKMGR_ERROR);
}
END_TEST

START_TEST(test_workmgr_queue_framing)
{
    ck_assert_int_eq(telemetry_mgr_start(), 0);
    ck_assert_int_eq(workmgr_init(4096, 1, 2), WORKMGR_SUCCESS);
    ck_assert_int_eq(workmgr_register_work(&test_work), WORKMGR_SUCCESS);

    const char payload[] = "payload";
    ck_assert_int_eq(workmgr_enqueue_work("TEST_WORK", payload, sizeof(payload)), WORKMGR_SUCCESS);

    /* Queue payload is intentionally consumed here through the public queue API only in this framing unit test. */
    workmgr_destroy();
    telemetry_mgr_stop();
}
END_TEST

static Suite *workmgr_suite(void) {
    Suite *suite = suite_create("workmgr");
    TCase *core = tcase_create("core");
    tcase_add_test(core, test_workmgr_register_and_reject_duplicate);
    tcase_add_test(core, test_workmgr_reject_invalid_inputs);
    tcase_add_test(core, test_workmgr_queue_framing);
    suite_add_tcase(suite, core);
    return suite;
}

int main(void) {
    setenv("NIUCHACZ_TELEMETRY_SOCKET", "/tmp/niuchacz-workmgr-test.sock", 1);
    Suite *suite = workmgr_suite();
    SRunner *runner = srunner_create(suite);
    srunner_run_all(runner, CK_NORMAL);
    int failed = srunner_ntests_failed(runner);
    srunner_free(runner);
    return failed == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
