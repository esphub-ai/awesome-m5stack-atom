// SPDX-License-Identifier: MIT
#pragma once

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Records whether eh_tunnel_enable() succeeded so /status can report it. */
void atoms3r_cam_stream_set_tunnel_enabled(bool enabled);
void atoms3r_cam_stream_start(void);

#ifdef __cplusplus
}
#endif
