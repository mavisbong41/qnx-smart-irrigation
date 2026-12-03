/* PLACEHOLDER - NOT IMPLEMENTED. Owner: P2 (feature/p2-control).
 * irrigation_edge entry point (P2-01). Replaced by the P2 work package. */
#include <stdio.h>
#include "irrigation/config.h"

int main(int argc, char **argv)
{
    run_config_t cfg;
    char err[160];
    int rc = config_from_args(&cfg, argc, argv, err, sizeof err);
    if (rc != 0) {
        fprintf(stderr, "irrigation_edge: %s\n", err);
        return 2;
    }
    fprintf(stderr, "irrigation_edge: NOT IMPLEMENTED (bootstrap placeholder)\n");
    return 3;
}
