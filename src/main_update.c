/* Columbia Street's update on its own, for tools/update_test.sh: checks GitHub (or CS_UPDATE_API) and installs into a
 * folder, with the certificates compiled in, as the app has them.
 *
 *   build/cs_update APP_DIR [--force]
 *   build/cs_update --certs             how many certificates are compiled in; fails if none load */
#include <stdio.h>
#include <string.h>

#include "cacert.h"
#include "https.h"
#include "update.h"

int main(int argc, char **argv)
{
    int ok = https_init_mem("ColumbiaStreet update test", cacert_pem, sizeof cacert_pem) == 0;
    if (argc == 2 && !strcmp(argv[1], "--certs")) {
        printf("certificates compiled in: %d\n", https_ca_count());
        return ok ? 0 : 1;
    }
    update_setup(&cs_release);
    return update_main(argc, argv);
}
