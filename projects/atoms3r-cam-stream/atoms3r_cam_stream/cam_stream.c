// SPDX-License-Identifier: MIT
#include "cam_stream.h"

#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include "driver/gpio.h"
#include "eh_agent.h"
#include "esp_camera.h"
#include "esp_event.h"
#include "esp_heap_caps.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "img_converters.h"

static const char *TAG = "atoms3r_cam";

/* Official M5Stack AtomS3R-CAM GPIO pinout */
#define CAM_PIN_POWER_EN 18 /* Active-low camera LDO enable */
#define CAM_PIN_PWDN     -1
#define CAM_PIN_RESET    -1
#define CAM_PIN_XCLK     21
#define CAM_PIN_SIOD     12
#define CAM_PIN_SIOC     9
#define CAM_PIN_D0       3
#define CAM_PIN_D1       42
#define CAM_PIN_D2       46
#define CAM_PIN_D3       48
#define CAM_PIN_D4       4
#define CAM_PIN_D5       17
#define CAM_PIN_D6       11
#define CAM_PIN_D7       13
#define CAM_PIN_VSYNC    10
#define CAM_PIN_HREF     14
#define CAM_PIN_PCLK     40

#define HTTP_PORT          80
#define MAX_MJPEG_STREAMS  3    /* concurrent /stream viewers (LAN + public tunnel) */
#define STREAM_TASK_STACK  8192
#define STREAM_TASK_PRIO   5

#define PART_BOUNDARY "123456789000000000000987654321"
static const char *STREAM_CONTENT_TYPE = "multipart/x-mixed-replace;boundary=" PART_BOUNDARY;
static const char *STREAM_BOUNDARY = "\r\n--" PART_BOUNDARY "\r\n";
static const char *STREAM_PART = "Content-Type: image/jpeg\r\nContent-Length: %zu\r\n\r\n";

static SemaphoreHandle_t s_cam_mutex = NULL;
static bool s_cam_ready = false;
static char s_sensor_name[24] = "unknown";
static int s_jpeg_quality = 80; /* 10..95 for software frame2jpg() */
static framesize_t s_frame_size = FRAMESIZE_QVGA;
static int s_vflip = 1;
static int s_hmirror = 0;
static uint32_t s_frames_sent = 0;
static float s_last_fps = 0.0f;
static char s_ip_str[16] = "";
static bool s_ip_ready = false;
static bool s_servers_started = false;
static bool s_announced = false;
static bool s_tunnel_enabled = false;
static SemaphoreHandle_t s_stream_slots = NULL;

static const char *sensor_pid_name(uint16_t pid)
{
    switch (pid) {
    case GC0308_PID:
        return "GC0308";
    case OV3660_PID:
        return "OV3660";
    case OV2640_PID:
        return "OV2640";
    case GC032A_PID:
        return "GC032A";
    default:
        return "UNKNOWN";
    }
}

static esp_err_t init_camera(void)
{
    /* Power on the camera sensor rail (GPIO18 active-low) */
    gpio_reset_pin((gpio_num_t)CAM_PIN_POWER_EN);
    gpio_set_direction((gpio_num_t)CAM_PIN_POWER_EN, GPIO_MODE_OUTPUT);
    gpio_set_pull_mode((gpio_num_t)CAM_PIN_POWER_EN, GPIO_PULLDOWN_ONLY);
    gpio_set_level((gpio_num_t)CAM_PIN_POWER_EN, 0);
    vTaskDelay(pdMS_TO_TICKS(200));

    camera_config_t config = {
        .pin_pwdn = CAM_PIN_PWDN,
        .pin_reset = CAM_PIN_RESET,
        .pin_xclk = CAM_PIN_XCLK,
        .pin_sccb_sda = CAM_PIN_SIOD,
        .pin_sccb_scl = CAM_PIN_SIOC,
        .pin_d7 = CAM_PIN_D7,
        .pin_d6 = CAM_PIN_D6,
        .pin_d5 = CAM_PIN_D5,
        .pin_d4 = CAM_PIN_D4,
        .pin_d3 = CAM_PIN_D3,
        .pin_d2 = CAM_PIN_D2,
        .pin_d1 = CAM_PIN_D1,
        .pin_d0 = CAM_PIN_D0,
        .pin_vsync = CAM_PIN_VSYNC,
        .pin_href = CAM_PIN_HREF,
        .pin_pclk = CAM_PIN_PCLK,
        .xclk_freq_hz = 20000000,
        .ledc_timer = LEDC_TIMER_0,
        .ledc_channel = LEDC_CHANNEL_0,
        .pixel_format = PIXFORMAT_RGB565,
        .frame_size = s_frame_size,
        .jpeg_quality = 14,
        .fb_count = 2,
        .fb_location = CAMERA_FB_IN_PSRAM,
        .grab_mode = CAMERA_GRAB_LATEST,
    };

    esp_err_t err = esp_camera_init(&config);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_camera_init failed: %s", esp_err_to_name(err));
        return err;
    }

    sensor_t *s = esp_camera_sensor_get();
    if (s) {
        snprintf(s_sensor_name, sizeof(s_sensor_name), "%s", sensor_pid_name(s->id.PID));
        s->set_vflip(s, s_vflip);
        if (s->id.PID == OV3660_PID) {
            s->set_brightness(s, 1);
            s->set_saturation(s, -2);
        } else if (s->id.PID == GC0308_PID) {
            s->set_hmirror(s, s_hmirror);
        }
        ESP_LOGI(TAG, "Camera initialized: sensor=%s (PID=0x%04x)", s_sensor_name, s->id.PID);
    }

    s_cam_ready = true;
    return ESP_OK;
}

static bool capture_jpeg(uint8_t **out_buf, size_t *out_len)
{
    if (!s_cam_ready || !s_cam_mutex) {
        return false;
    }
    if (xSemaphoreTake(s_cam_mutex, pdMS_TO_TICKS(2000)) != pdTRUE) {
        return false;
    }

    camera_fb_t *fb = esp_camera_fb_get();
    if (!fb) {
        xSemaphoreGive(s_cam_mutex);
        ESP_LOGW(TAG, "Camera capture failed");
        return false;
    }

    bool ok = false;
    if (fb->format == PIXFORMAT_JPEG) {
        uint8_t *copy = (uint8_t *)malloc(fb->len);
        if (copy) {
            memcpy(copy, fb->buf, fb->len);
            *out_buf = copy;
            *out_len = fb->len;
            ok = true;
        }
    } else {
        ok = frame2jpg(fb, (uint8_t)s_jpeg_quality, out_buf, out_len);
    }

    esp_camera_fb_return(fb);
    xSemaphoreGive(s_cam_mutex);
    return ok;
}

static const char *framesize_name(framesize_t fs)
{
    switch (fs) {
    case FRAMESIZE_QQVGA:
        return "qqvga";
    case FRAMESIZE_QVGA:
        return "qvga";
    case FRAMESIZE_CIF:
        return "cif";
    case FRAMESIZE_VGA:
        return "vga";
    default:
        return "qvga";
    }
}

static int active_viewers(void)
{
    if (!s_stream_slots) {
        return 0;
    }
    return MAX_MJPEG_STREAMS - (int)uxSemaphoreGetCount(s_stream_slots);
}

static int format_status_json(char *buf, size_t len)
{
    wifi_ap_record_t ap = {0};
    int rssi = 0;
    if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK) {
        rssi = ap.rssi;
    }
    size_t free_psram = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
    size_t free_heap = esp_get_free_heap_size();

    return snprintf(
        buf,
        len,
        "{\"board\":\"m5stack/atoms3r-cam\",\"camera_ready\":%s,\"sensor\":\"%s\","
        "\"ip\":\"%s\",\"url\":\"http://%s/\",\"stream\":\"http://%s/stream\","
        "\"capture\":\"http://%s/capture\",\"framesize\":\"%s\",\"quality\":%d,"
        "\"vflip\":%d,\"hmirror\":%d,\"fps\":%.1f,\"frames\":%" PRIu32 ","
        "\"viewers\":%d,\"tunnel\":{\"enabled\":%s,\"active\":%s},"
        "\"rssi\":%d,\"free_psram\":%zu,\"free_heap\":%zu}",
        s_cam_ready ? "true" : "false",
        s_sensor_name,
        s_ip_str,
        s_ip_str,
        s_ip_str,
        s_ip_str,
        framesize_name(s_frame_size),
        s_jpeg_quality,
        s_vflip,
        s_hmirror,
        (double)s_last_fps,
        s_frames_sent,
        active_viewers(),
        s_tunnel_enabled ? "true" : "false",
        eh_tunnel_active() ? "true" : "false",
        rssi,
        free_psram,
        free_heap);
}

static const char INDEX_HTML[] =
    "<!DOCTYPE html><html><head><meta charset='utf-8'>"
    "<meta name='viewport' content='width=device-width,initial-scale=1'>"
    "<title>AtomS3R-CAM Live Stream</title>"
    "<style>"
    "*{box-sizing:border-box}body{margin:0;background:#0d1117;color:#e6edf3;font-family:system-ui,-apple-system,sans-serif;"
    "display:flex;flex-direction:column;align-items:center;padding:20px;gap:16px}"
    ".card{background:#161b22;border:1px solid #30363d;border-radius:14px;padding:16px;width:100%;max-width:680px}"
    "h1{margin:0 0 6px;font-size:20px;display:flex;align-items:center;justify-content:space-between}"
    ".badge{font-size:12px;background:#1f6feb;padding:3px 10px;border-radius:999px}"
    ".view{width:100%;background:#010409;border-radius:10px;overflow:hidden;display:flex;justify-content:center;min-height:240px;align-items:center}"
    "img{max-width:100%;height:auto;display:block}"
    ".row{display:flex;flex-wrap:wrap;gap:10px;margin-top:12px;align-items:center}"
    "button,select{background:#21262d;color:#e6edf3;border:1px solid #30363d;border-radius:8px;padding:8px 12px;cursor:pointer;font-size:14px}"
    "button:hover{background:#30363d}button.primary{background:#238636;border-color:#2ea043}"
    "label{font-size:13px;color:#8b949e;display:flex;align-items:center;gap:6px}"
    ".meta{font-size:12px;color:#8b949e;font-family:monospace;margin-top:8px;word-break:break-all}"
    "</style></head><body>"
    "<div class='card'>"
    "<h1><span>AtomS3R-CAM</span><span class='badge' id='sensor'>loading...</span></h1>"
    "<div class='view'><img id='stream' alt='Live Stream'></div>"
    "<div class='row'>"
    "<button class='primary' id='toggleBtn'>Start Stream</button>"
    "<button id='snapBtn'>Snapshot</button>"
    "<label>Size <select id='sizeSel'>"
    "<option value='qqvga'>QQVGA 160x120</option>"
    "<option value='qvga' selected>QVGA 320x240</option>"
    "<option value='cif'>CIF 400x296</option>"
    "<option value='vga'>VGA 640x480</option>"
    "</select></label>"
    "<label>Quality <input id='qualRng' type='range' min='20' max='95' value='80'><span id='qualVal'>80</span></label>"
    "<button id='vflipBtn'>V-Flip</button>"
    "<button id='hmirBtn'>H-Mirror</button>"
    "</div>"
    "<div class='meta' id='meta'>Connecting...</div>"
    "</div>"
    "<script>"
    "const streamUrl='/stream';"
    "const img=document.getElementById('stream');"
    "const toggleBtn=document.getElementById('toggleBtn');"
    "let streaming=false,vflip=1,hmirror=0;"
    "function setStream(on){streaming=on;if(on){img.src=streamUrl+'?t='+Date.now();toggleBtn.textContent='Stop Stream';}"
    "else{img.src='/capture?t='+Date.now();toggleBtn.textContent='Start Stream';}}"
    "toggleBtn.onclick=()=>setStream(!streaming);"
    "document.getElementById('snapBtn').onclick=()=>{window.open('/capture?t='+Date.now(),'_blank');};"
    "async function ctrl(k,v){await fetch(`/control?var=${k}&val=${v}`,{method:'POST'});refreshStatus();}"
    "document.getElementById('sizeSel').onchange=e=>ctrl('framesize',e.target.value);"
    "const qr=document.getElementById('qualRng'),qv=document.getElementById('qualVal');"
    "qr.oninput=()=>qv.textContent=qr.value;"
    "qr.onchange=()=>ctrl('quality',qr.value);"
    "document.getElementById('vflipBtn').onclick=()=>{vflip=vflip?0:1;ctrl('vflip',vflip);};"
    "document.getElementById('hmirBtn').onclick=()=>{hmirror=hmirror?0:1;ctrl('hmirror',hmirror);};"
    "async function refreshStatus(){"
    "try{const r=await fetch('/status');const d=await r.json();"
    "document.getElementById('sensor').textContent=`${d.sensor} | ${d.fps} fps`;"
    "document.getElementById('sizeSel').value=String(d.framesize);"
    "qr.value=d.quality;qv.textContent=d.quality;vflip=d.vflip;hmirror=d.hmirror;"
    "const via=location.protocol==='https:'?`EspHub ${location.host}`:`LAN ${d.ip}`;"
    "document.getElementById('meta').textContent=`${via} | Viewers ${d.viewers} | RSSI ${d.rssi} dBm | PSRAM ${Math.round(d.free_psram/1024)} KB`;"
    "}catch(e){}}"
    "setStream(true);refreshStatus();setInterval(refreshStatus,2500);"
    "</script></body></html>";

static esp_err_t index_handler(httpd_req_t *req)
{
    httpd_resp_set_type(req, "text/html");
    return httpd_resp_send(req, INDEX_HTML, HTTPD_RESP_USE_STRLEN);
}

static esp_err_t status_handler(httpd_req_t *req)
{
    char json[640];
    format_status_json(json, sizeof(json));
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");
    return httpd_resp_send(req, json, HTTPD_RESP_USE_STRLEN);
}

static esp_err_t capture_handler(httpd_req_t *req)
{
    uint8_t *jpg_buf = NULL;
    size_t jpg_len = 0;
    if (!capture_jpeg(&jpg_buf, &jpg_len)) {
        httpd_resp_send_500(req);
        return ESP_FAIL;
    }

    httpd_resp_set_type(req, "image/jpeg");
    httpd_resp_set_hdr(req, "Content-Disposition", "inline; filename=atoms3r-cam.jpg");
    httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");
    esp_err_t res = httpd_resp_send(req, (const char *)jpg_buf, (ssize_t)jpg_len);
    free(jpg_buf);
    if (res == ESP_OK) {
        s_frames_sent++;
    }
    return res;
}

static esp_err_t control_handler(httpd_req_t *req)
{
    char query[128] = {0};
    char var[32] = {0};
    char val_str[32] = {0};

    if (httpd_req_get_url_query_str(req, query, sizeof(query)) != ESP_OK ||
        httpd_query_key_value(query, "var", var, sizeof(var)) != ESP_OK ||
        httpd_query_key_value(query, "val", val_str, sizeof(val_str)) != ESP_OK) {
        httpd_resp_send_404(req);
        return ESP_FAIL;
    }

    int val = atoi(val_str);
    sensor_t *s = esp_camera_sensor_get();
    if (!s || !s_cam_mutex) {
        httpd_resp_send_500(req);
        return ESP_FAIL;
    }

    int rc = 0;
    if (xSemaphoreTake(s_cam_mutex, pdMS_TO_TICKS(2000)) == pdTRUE) {
        if (strcmp(var, "framesize") == 0) {
            framesize_t target = FRAMESIZE_INVALID;
            if (strcmp(val_str, "qqvga") == 0) {
                target = FRAMESIZE_QQVGA;
            } else if (strcmp(val_str, "qvga") == 0) {
                target = FRAMESIZE_QVGA;
            } else if (strcmp(val_str, "cif") == 0) {
                target = FRAMESIZE_CIF;
            } else if (strcmp(val_str, "vga") == 0) {
                target = FRAMESIZE_VGA;
            }
            if (target != FRAMESIZE_INVALID) {
                rc = s->set_framesize(s, target);
                if (rc == 0) {
                    s_frame_size = target;
                }
            } else {
                rc = -1;
            }
        } else if (strcmp(var, "quality") == 0) {
            if (val < 10) val = 10;
            if (val > 95) val = 95;
            s_jpeg_quality = val;
        } else if (strcmp(var, "vflip") == 0) {
            s_vflip = val ? 1 : 0;
            rc = s->set_vflip(s, s_vflip);
        } else if (strcmp(var, "hmirror") == 0) {
            s_hmirror = val ? 1 : 0;
            rc = s->set_hmirror(s, s_hmirror);
        } else {
            rc = -1;
        }
        xSemaphoreGive(s_cam_mutex);
    } else {
        rc = -1;
    }

    httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");
    if (rc != 0) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "invalid parameter");
        return ESP_FAIL;
    }
    return httpd_resp_sendstr(req, "OK");
}

/* Runs on a dedicated worker task: the MJPEG response never returns while a viewer is
 * connected, so it must not occupy the single HTTP server task that also serves /, /status,
 * /capture and /control on the same port (the port exposed through the EspHub tunnel). */
static esp_err_t send_mjpeg_stream(httpd_req_t *req)
{
    esp_err_t res = httpd_resp_set_type(req, STREAM_CONTENT_TYPE);
    if (res != ESP_OK) {
        return res;
    }
    httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");
    httpd_resp_set_hdr(req, "X-Framerate", "15");

    char part_buf[96];
    int64_t last_ts = esp_timer_get_time();

    while (true) {
        uint8_t *jpg_buf = NULL;
        size_t jpg_len = 0;
        if (!capture_jpeg(&jpg_buf, &jpg_len)) {
            vTaskDelay(pdMS_TO_TICKS(50));
            continue;
        }

        int hlen = snprintf(part_buf, sizeof(part_buf), STREAM_PART, jpg_len);
        res = httpd_resp_send_chunk(req, STREAM_BOUNDARY, strlen(STREAM_BOUNDARY));
        if (res == ESP_OK) {
            res = httpd_resp_send_chunk(req, part_buf, hlen);
        }
        if (res == ESP_OK) {
            res = httpd_resp_send_chunk(req, (const char *)jpg_buf, jpg_len);
        }
        free(jpg_buf);

        if (res != ESP_OK) {
            break;
        }

        s_frames_sent++;
        int64_t now = esp_timer_get_time();
        int64_t dt_us = now - last_ts;
        last_ts = now;
        if (dt_us > 0) {
            float inst_fps = 1000000.0f / (float)dt_us;
            s_last_fps = (s_last_fps == 0.0f) ? inst_fps : (s_last_fps * 0.8f + inst_fps * 0.2f);
        }
    }

    return res;
}

static void stream_worker(void *arg)
{
    httpd_req_t *req = (httpd_req_t *)arg;
    send_mjpeg_stream(req);
    httpd_req_async_handler_complete(req);
    xSemaphoreGive(s_stream_slots);
    vTaskDelete(NULL);
}

static esp_err_t stream_handler(httpd_req_t *req)
{
    if (!s_stream_slots || xSemaphoreTake(s_stream_slots, 0) != pdTRUE) {
        httpd_resp_set_status(req, "503 Service Unavailable");
        httpd_resp_set_hdr(req, "Retry-After", "5");
        return httpd_resp_sendstr(req, "Too many viewers");
    }

    httpd_req_t *async_req = NULL;
    esp_err_t err = httpd_req_async_handler_begin(req, &async_req);
    if (err != ESP_OK) {
        xSemaphoreGive(s_stream_slots);
        return err;
    }
    if (xTaskCreate(stream_worker, "cam_stream", STREAM_TASK_STACK, async_req, STREAM_TASK_PRIO, NULL) != pdPASS) {
        httpd_req_async_handler_complete(async_req);
        xSemaphoreGive(s_stream_slots);
        ESP_LOGE(TAG, "Failed to start MJPEG stream task");
        return ESP_FAIL;
    }
    return ESP_OK;
}

static void start_http_servers(void)
{
    if (s_servers_started) {
        return;
    }

    httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
    cfg.server_port = HTTP_PORT;
    cfg.ctrl_port = 32768;
    /* LAN browsers + EspHub tunnel loopback connections + long-lived MJPEG viewers. */
    cfg.max_open_sockets = 10;
    cfg.max_uri_handlers = 8;
    cfg.lru_purge_enable = true;
    cfg.stack_size = 8192;

    httpd_handle_t web_server = NULL;
    if (httpd_start(&web_server, &cfg) != ESP_OK) {
        ESP_LOGE(TAG, "Failed to start web server on port %d", HTTP_PORT);
        return;
    }

    const httpd_uri_t uris[] = {
        {.uri = "/", .method = HTTP_GET, .handler = index_handler},
        {.uri = "/status", .method = HTTP_GET, .handler = status_handler},
        {.uri = "/capture", .method = HTTP_GET, .handler = capture_handler},
        {.uri = "/control", .method = HTTP_POST, .handler = control_handler},
        {.uri = "/stream", .method = HTTP_GET, .handler = stream_handler},
    };
    for (size_t i = 0; i < sizeof(uris) / sizeof(uris[0]); i++) {
        httpd_register_uri_handler(web_server, &uris[i]);
    }
    ESP_LOGI(TAG, "Web server started on http://%s/ (MJPEG at /stream)", s_ip_str);
    s_servers_started = true;
}

static void on_got_ip(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    (void)base;
    (void)id;
    ip_event_got_ip_t *event = (ip_event_got_ip_t *)data;
    snprintf(s_ip_str, sizeof(s_ip_str), IPSTR, IP2STR(&event->ip_info.ip));
    s_ip_ready = true;
    s_announced = false;
    ESP_LOGI(TAG, "Got IP: %s | Web: http://%s/ | Stream: http://%s/stream", s_ip_str, s_ip_str, s_ip_str);
}

static void check_existing_ip(void)
{
    if (s_ip_ready) {
        return;
    }
    esp_netif_t *netif = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
    if (!netif) {
        return;
    }
    esp_netif_ip_info_t info = {0};
    if (esp_netif_get_ip_info(netif, &info) == ESP_OK && info.ip.addr != 0) {
        snprintf(s_ip_str, sizeof(s_ip_str), IPSTR, IP2STR(&info.ip));
        s_ip_ready = true;
        ESP_LOGI(TAG, "Detected IP: %s | Web: http://%s/ | Stream: http://%s/stream", s_ip_str, s_ip_str, s_ip_str);
    }
}

void atoms3r_cam_stream_set_tunnel_enabled(bool enabled)
{
    s_tunnel_enabled = enabled;
}

void atoms3r_cam_stream_start(void)
{
    s_cam_mutex = xSemaphoreCreateMutex();
    s_stream_slots = xSemaphoreCreateCounting(MAX_MJPEG_STREAMS, MAX_MJPEG_STREAMS);
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, &on_got_ip, NULL));

    if (init_camera() != ESP_OK) {
        ESP_LOGE(TAG, "Camera init failed; HTTP server will still serve /status for diagnostics");
    }

    while (true) {
        check_existing_ip();
        if (s_ip_ready && !s_servers_started) {
            start_http_servers();
        }
        if (s_ip_ready && !s_announced && eh_connected()) {
            char json[640];
            format_status_json(json, sizeof(json));
            eh_event("camera_ready", json);
            s_announced = true;
            ESP_LOGI(TAG, "Announced camera_ready to EspHub: %s", json);
        }

        char *msg = eh_message_receive();
        if (msg) {
            char json[640];
            format_status_json(json, sizeof(json));
            eh_message_send(json, NULL);
            free(msg);
        }

        vTaskDelay(pdMS_TO_TICKS(200));
    }
}
