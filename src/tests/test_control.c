#include <check.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include "control/control.h"

static int i_connect_control(const char *socket_path)
{
    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    ck_assert_int_ge(fd, 0);

    struct sockaddr_un address;
    memset(&address, 0, sizeof(address));
    address.sun_family = AF_UNIX;
    int path_length = snprintf(address.sun_path, sizeof(address.sun_path), "%s", socket_path);
    ck_assert_int_gt(path_length, 0);
    ck_assert_int_lt(path_length, (int)sizeof(address.sun_path));

    ck_assert_int_eq(connect(fd, (struct sockaddr *)&address, sizeof(address)), 0);
    return fd;
}

static void i_send_and_receive(const char *socket_path,
                               const char *command,
                               char *response,
                               size_t response_size)
{
    int fd = i_connect_control(socket_path);

    size_t command_length = strlen(command);
    ck_assert_int_eq((int)send(fd, command, command_length, 0), (int)command_length);
    shutdown(fd, SHUT_WR);

    control_periodic_check();

    ssize_t received = recv(fd, response, response_size - 1, 0);
    ck_assert_int_ge(received, 0);
    response[received] = '\0';
    close(fd);
}

START_TEST(test_control_ping)
{
    const char *socket_path = "/tmp/niuchacz-control-test.sock";
    unlink(socket_path);

    ck_assert_int_eq(control_start(socket_path), CONTROL_SUCCESS);

    char response[256];
    i_send_and_receive(socket_path, "ping\n", response, sizeof(response));
    ck_assert_str_eq(response, "OK\nPONG\n");

    i_send_and_receive(socket_path, "status\n", response, sizeof(response));
    ck_assert_ptr_nonnull(strstr(response, "daemon.state=running"));
    ck_assert_ptr_nonnull(strstr(response, "workers.active=0"));

    i_send_and_receive(socket_path, "workers\n", response, sizeof(response));
    ck_assert_ptr_nonnull(strstr(response, "PID NAME STATE"));
    ck_assert_ptr_nonnull(strstr(response, "active=0"));

    i_send_and_receive(socket_path, "workmgr\n", response, sizeof(response));
    ck_assert_ptr_nonnull(strstr(response, "ring_buffer.bytes=0"));

    i_send_and_receive(socket_path, "unknown\n", response, sizeof(response));
    ck_assert_str_eq(response,
                     "ERROR=UNKNOWN_COMMAND\nMESSAGE=unknown control command\n");

    control_stop();
}
END_TEST

static Suite *control_suite(void)
{
    Suite *suite = suite_create("control");
    TCase *core = tcase_create("core");
    tcase_add_test(core, test_control_ping);
    suite_add_tcase(suite, core);
    return suite;
}

int main(void)
{
    Suite *suite = control_suite();
    SRunner *runner = srunner_create(suite);
    srunner_run_all(runner, CK_NORMAL);
    int failed = srunner_ntests_failed(runner);
    srunner_free(runner);
    return failed == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
