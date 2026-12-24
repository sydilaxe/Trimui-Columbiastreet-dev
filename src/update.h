/* Self-update (brickio's appupdate): Columbia Street's release, its package for this device, and the files that are the
 * player's. */
#pragma once
#include "appupdate.h"

#ifdef CS_BRICKPRO
#define CS_DEVICE "brickpro"
#else
#define CS_DEVICE "brick"
#endif
extern const UpdateApp cs_release;
