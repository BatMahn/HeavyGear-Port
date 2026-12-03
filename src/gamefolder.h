#ifndef HG_GAMEFOLDER_H
#define HG_GAMEFOLDER_H

#include <stdbool.h>

/* Returns 0 with an SDL-allocated path, 1 on cancellation, or -1 on error. Requires SDL video. */
int gamefolder_select(char **path, bool choose);

#endif
