// SPDX-License-Identifier: MIT
#include "eh_agent.h"
#include "esp_log.h"
#include "cam_stream.h"

void app_main(void)
{
    /* Publish the dashboard on port 80 through EspHub's owner-only reverse tunnel
     * (https://<device-slug>.esphub.sh). Enabled before eh_agent_start() so the first
     * hello already advertises the tunnel. Buffers are pre-allocated in PSRAM; a failure
     * only disables public access, the LAN dashboard keeps working. */
    eh_tunnel_config_t tunnel = EH_TUNNEL_CONFIG_DEFAULT();
    tunnel.local_port = 80;
    tunnel.max_streams = 5;            /* page + /status polling + BLE actions + MJPEG viewer(s) */
    tunnel.stream_rx_buf_bytes = 8192;
    tunnel.stream_tx_buf_bytes = 16384; /* one full tunnel frame per read for JPEG data */
    esp_err_t tunnel_err = eh_tunnel_enable(&tunnel);
    if (tunnel_err != ESP_OK) {
        ESP_LOGE("atoms3r_cam", "eh_tunnel_enable failed: %s", esp_err_to_name(tunnel_err));
    }
    atoms3r_cam_stream_set_tunnel_enabled(tunnel_err == ESP_OK);

    ESP_ERROR_CHECK(eh_agent_start());
    ESP_ERROR_CHECK(eh_manage_wifi());
    atoms3r_cam_stream_start();
}
