/* Host updater: does what the app does when you press A on the update prompt,
 * from the command line, for tests (tools/fake_github.py) and for trying a
 * release before it reaches the TrimUI.
 *
 * usage: cs_update APP_DIR [--force]
 *   checks GitHub (or CS_UPDATE_API) for a release newer than CS_VERSION and
 *   installs it into APP_DIR (HTTPS checked with the certificates compiled in)
 *        cs_update --certs
 *   says how many certificates are compiled in, and fails if none load */
#include <stdio.h>
#include <string.h>

#include "engine.h"
#include "net.h"
#include "update.h"

int main(int argc, char **argv)
{
    if (argc < 2) {
        fprintf(stderr, "usage: cs_update APP_DIR [--force] | --certs\n");
        return 2;
    }
    if (!strcmp(argv[1], "--certs")) {
        int ok = net_init() == 0;
        printf("certificates compiled in: %d\n", net_ca_count());
        return ok ? 0 : 1;
    }
    const char *dir = argv[1];
    int force = argc > 2 && !strcmp(argv[2], "--force");
    net_init();
    const UpdateStatus *u = update_status();
    if (update_check()) {
        fprintf(stderr, "%s\n", u->err);
        return 1;
    }
    printf("this is v" CS_VERSION ", the latest release is v%s\n", u->latest);
    if (u->state != UP_AVAILABLE && !force)
        return 0;
    if (update_install(dir)) {
        fprintf(stderr, "update failed: %s\n", u->err);
        return 1;
    }
    printf("installed v%s into %s\n", u->latest, dir);
    return 0;
}
