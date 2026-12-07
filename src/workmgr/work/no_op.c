#include <stddef.h>

#include "workmgr/workmgr.h"

static int i_no_op_process(const void *payload, size_t payload_size) {
    (void)payload;
    (void)payload_size;
    return 0;
}

WorkDescriptor_t no_op_work = {
    .work_type_name = "NO_OP",
    .work_process = i_no_op_process
};
