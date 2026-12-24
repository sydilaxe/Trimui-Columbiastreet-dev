#include "update.h"

#include <string.h>

#include "engine.h"

/* the song, the log, brickio's audio choices, the outputs' routing, the sampler's recordings and the bounces */
static int mine(const char *rel, int exists)
{
    (void)exists;
    return !strncmp(rel, "columbia.sav", 12) || !strcmp(rel, "log.txt") || !strcmp(rel, "audio.txt") ||
           !strcmp(rel, "routing.txt") || !strncmp(rel, "rec/", 4) || !strncmp(rel, "bounce/", 7);
}

const UpdateApp cs_release = {
    .repo = "sydilaxe/Trimui-Columbiastreet-dev",
    .version = CS_VERSION,
    .asset = "ColumbiaStreet-mustardos-" CS_DEVICE ".muxapp",
    .folder = "Columbia Street/",
    .binary = "columbia",
    .api_env = "CS_UPDATE_API",
    .mine = mine,
};
