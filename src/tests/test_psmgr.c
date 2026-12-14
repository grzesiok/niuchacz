#include <check.h>
#include <stdlib.h>
#include <unistd.h>

#include "psmgr/psmgr.h"
#include "algorithms/telemetry/telemetry.h"

static void test_worker_exit(void *ctx) {
    (void)ctx;
    pause();
}

START_TEST(test_psmgr_init_and_spawn)
{
    ck_assert_int_eq(telemetry_mgr_start(), 0);
    ck_assert_int_eq(psmgr_init(4), PSMGR_SUCCESS);

    pid_t pid = psmgr_spawn_worker("TEST_WORKER", test_worker_exit, NULL);
    ck_assert_int_gt(pid, 0);

    for (int i = 0; i < 20; i++) {
        psmgr_periodic_check();
        usleep(5000);
    }
    psmgr_destroy();
    telemetry_mgr_stop();
}
END_TEST

START_TEST(test_psmgr_dynamic_expansion)
{
    ck_assert_int_eq(telemetry_mgr_start(), 0);
    ck_assert_int_eq(psmgr_init(1), PSMGR_SUCCESS);

    pid_t first = psmgr_spawn_worker("BLOCKING_ONE", test_worker_exit, NULL);
    ck_assert_int_gt(first, 0);

    pid_t second = psmgr_spawn_worker("BLOCKING_TWO", test_worker_exit, NULL);
    ck_assert_int_gt(second, 0);

    psmgr_stop_all_workers();
    psmgr_destroy();
    telemetry_mgr_stop();
}
END_TEST

START_TEST(test_psmgr_invalid_arguments)
{
    ck_assert_int_eq(psmgr_init(0), PSMGR_ERROR);
}
END_TEST

static Suite *psmgr_suite(void) {
    Suite *suite = suite_create("psmgr");
    TCase *core = tcase_create("core");
    tcase_add_test(core, test_psmgr_init_and_spawn);
    tcase_add_test(core, test_psmgr_dynamic_expansion);
    tcase_add_test(core, test_psmgr_invalid_arguments);
    suite_add_tcase(suite, core);
    return suite;
}

int main(void) {
    setenv("NIUCHACZ_TELEMETRY_SOCKET", "/tmp/niuchacz-psmgr-test.sock", 1);
    Suite *suite = psmgr_suite();
    SRunner *runner = srunner_create(suite);
    srunner_run_all(runner, CK_NORMAL);
    int failed = srunner_ntests_failed(runner);
    srunner_free(runner);
    return failed == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
