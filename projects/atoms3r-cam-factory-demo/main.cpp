// SPDX-License-Identifier: MIT
#include "eh_agent.h"

extern "C" int atoms3r_cam_factory_main(void);

extern "C" void app_main(void)
{
    ESP_ERROR_CHECK(eh_agent_start());
    atoms3r_cam_factory_main();
}
