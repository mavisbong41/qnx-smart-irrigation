/* PLACEHOLDER - NOT IMPLEMENTED. Owner: P3 (feature/p3-ipc-security).
 * ipc_security_broker entry point (P3-01..P3-07). */
#include <stdio.h>
#include "irrigation/config.h"

int main(int argc, char **argv)
{
    run_config_t cfg;
    char err[160];
    int rc = config_from_args(&cfg, argc, argv, err, sizeof err);
    if (rc != 0) {
        fprintf(stderr, "ipc_security_broker: %s\n", err);
        return 2;
    }
    fprintf(stderr, "ipc_security_broker: NOT IMPLEMENTED (bootstrap placeholder)\n");
    return 3;
}
