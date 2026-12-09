// SPDX-License-Identifier: MIT
#include "eh_agent.h"
#include "cam_hdmi.h"

extern "C" void app_main(void)
{
    ESP_ERROR_CHECK(eh_agent_start());
    ESP_ERROR_CHECK(eh_manage_wifi());
    atoms3r_cam_hdmi_start();
}
