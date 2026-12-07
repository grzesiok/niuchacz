#include <check.h>
#include <stdlib.h>

#include "workmgr/work/no_op.h"

START_TEST(test_no_op_descriptor)
{
    ck_assert_ptr_nonnull(no_op_work.work_process);
    ck_assert_str_eq(no_op_work.work_type_name, "NO_OP");
    ck_assert_int_eq(no_op_work.work_process(NULL, 0), 0);
}
END_TEST

static Suite *no_op_suite(void) {
    Suite *suite = suite_create("no_op_work");
    TCase *core = tcase_create("core");
    tcase_add_test(core, test_no_op_descriptor);
    suite_add_tcase(suite, core);
    return suite;
}

int main(void) {
    Suite *suite = no_op_suite();
    SRunner *runner = srunner_create(suite);
    srunner_run_all(runner, CK_NORMAL);
    int failed = srunner_ntests_failed(runner);
    srunner_free(runner);
    return failed == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
