#ifndef NIUCHACZ_CONTROL_H
#define NIUCHACZ_CONTROL_H

#define CONTROL_SUCCESS 0
#define CONTROL_ERROR  -1

#define CONTROL_DEFAULT_SOCKET "/run/niuchacz/control.sock"

int control_start(const char *socket_path);
void control_periodic_check(void);
void control_stop(void);

#endif /* NIUCHACZ_CONTROL_H */
