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

#include "ble_keyboard.h"
#include "cJSON.h"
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

    ble_keyboard_status_t ble = {0};
    ble_keyboard_get_status(&ble);

    return snprintf(
        buf,
        len,
        "{\"board\":\"m5stack/atoms3r-cam\",\"camera_ready\":%s,\"sensor\":\"%s\","
        "\"ip\":\"%s\",\"url\":\"http://%s/\",\"stream\":\"http://%s/stream\","
        "\"capture\":\"http://%s/capture\",\"framesize\":\"%s\",\"quality\":%d,"
        "\"vflip\":%d,\"hmirror\":%d,\"fps\":%.1f,\"frames\":%" PRIu32 ","
        "\"viewers\":%d,\"tunnel\":{\"enabled\":%s,\"active\":%s},"
        "\"rssi\":%d,\"free_psram\":%zu,\"free_heap\":%zu,"
        "\"ble\":{\"ready\":%s,\"name\":\"%s\",\"connected\":%s,\"encrypted\":%s,"
        "\"advertising\":%s,\"bonds\":%d,\"caps_lock\":%s,\"password_set\":%s,"
        "\"password_len\":%zu,\"wake_delay_ms\":%u,\"key_delay_ms\":%u,"
        "\"clear_before_type\":%s,\"busy\":%s,\"unlock_count\":%" PRIu32 ","
        "\"last_result\":\"%s\"}}",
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
        free_heap,
        ble.ready ? "true" : "false",
        ble.device_name,
        ble.connected ? "true" : "false",
        ble.encrypted ? "true" : "false",
        ble.advertising ? "true" : "false",
        ble.bond_count,
        ble.caps_lock ? "true" : "false",
        ble.password_set ? "true" : "false",
        ble.password_len,
        (unsigned)ble.wake_delay_ms,
        (unsigned)ble.key_delay_ms,
        ble.clear_before_type ? "true" : "false",
        ble.busy ? "true" : "false",
        ble.unlock_count,
        ble.last_result);
}

static const char INDEX_HTML[] =
    "<!DOCTYPE html><html><head><meta charset='utf-8'>"
    "<meta name='viewport' content='width=device-width,initial-scale=1'>"
    "<title>AtomS3R-CAM Live Stream & BLE Unlocker</title>"
    "<style>"
    "*{box-sizing:border-box}body{margin:0;background:#0d1117;color:#e6edf3;font-family:system-ui,-apple-system,sans-serif;"
    "display:flex;flex-direction:column;align-items:center;padding:20px;gap:16px}"
    ".card{background:#161b22;border:1px solid #30363d;border-radius:14px;padding:16px;width:100%;max-width:680px}"
    "h1,h2{margin:0 0 10px;display:flex;align-items:center;justify-content:space-between;gap:8px;flex-wrap:wrap}"
    "h1{font-size:20px}h2{font-size:17px}"
    ".badge{font-size:12px;background:#1f6feb;padding:3px 10px;border-radius:999px;font-weight:500}"
    ".badge.ok{background:#238636}.badge.warn{background:#9e6a03}.badge.err{background:#da3633}"
    ".view{width:100%;background:#010409;border-radius:10px;overflow:hidden;display:flex;justify-content:center;min-height:240px;align-items:center}"
    "img{max-width:100%;height:auto;display:block}"
    ".row{display:flex;flex-wrap:wrap;gap:10px;margin-top:12px;align-items:center}"
    "button,select,input[type=password],input[type=text],input[type=number]{background:#21262d;color:#e6edf3;border:1px solid #30363d;border-radius:8px;padding:8px 12px;font-size:14px}"
    "button,select{cursor:pointer}"
    "button:hover:not(:disabled){background:#30363d}button:disabled{opacity:.45;cursor:not-allowed}"
    "button.primary{background:#238636;border-color:#2ea043}button.primary:hover:not(:disabled){background:#2ea043}"
    "button.blue{background:#1f6feb;border-color:#388bfd}button.blue:hover:not(:disabled){background:#388bfd}"
    "button.danger{background:#21262d;border-color:#f85149;color:#f85149}button.danger:hover:not(:disabled){background:#da3633;color:#fff}"
    "input[type=password],input[type=text]{flex:1;min-width:180px}"
    "input[type=number]{width:92px}"
    "label{font-size:13px;color:#8b949e;display:flex;align-items:center;gap:6px}"
    ".meta{font-size:12px;color:#8b949e;font-family:monospace;margin-top:8px;word-break:break-all}"
    ".msg{font-size:13px;margin-top:10px;min-height:18px;color:#58a6ff}"
    ".msg.ok{color:#3fb950}.msg.err{color:#f85149}"
    ".hint{font-size:12px;color:#8b949e;margin-top:10px;line-height:1.5}"
    "details{margin-top:12px;border-top:1px solid #21262d;padding-top:10px}"
    "summary{cursor:pointer;font-size:13px;color:#8b949e;user-select:none}"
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
    "<div class='card'>"
    "<h2><span>BLE 蓝牙键盘 · Mac 解锁</span><span class='badge' id='bleBadge'>loading...</span></h2>"
    "<div class='meta' id='bleMeta'>BLE 初始化中...</div>"
    "<div class='row'>"
    "<button class='primary' id='unlockBtn' disabled>唤醒并解锁 Mac</button>"
    "<button class='blue' id='wakeBtn' disabled>仅唤醒测试</button>"
    "<button class='danger' id='clearBondsBtn'>清除蓝牙配对</button>"
    "</div>"
    "<div class='row'>"
    "<input type='password' id='pwdInput' placeholder='输入 Mac 锁屏密码（保存于设备 NVS）' autocomplete='new-password'>"
    "<button id='togglePwdBtn' type='button'>显示</button>"
    "<button class='blue' id='savePwdBtn' type='button'>保存密码</button>"
    "<button id='clearPwdBtn' type='button'>清除密码</button>"
    "</div>"
    "<div class='msg' id='bleMsg'></div>"
    "<details><summary>高级时序设置（唤醒等待 / 按键间隔）</summary>"
    "<div class='row'>"
    "<label>唤醒等待(ms)<input type='number' id='wakeMs' min='200' max='10000' step='100' value='1500'></label>"
    "<label>按键间隔(ms)<input type='number' id='keyMs' min='10' max='200' step='5' value='30'></label>"
    "<label><input type='checkbox' id='clearPre' checked>输入前 Cmd+A 清空</label>"
    "<button id='saveCfgBtn' type='button'>保存时序</button>"
    "</div></details>"
    "<div class='hint'>首次使用：在 Mac「系统设置 → 蓝牙」中连接 <b>AtomS3R-CAM KB</b>，然后在此保存锁屏密码。"
    "锁屏时点击「唤醒并解锁 Mac」，设备将通过蓝牙键盘唤醒屏幕、输入密码并回车解锁。密码仅保存在设备本地 NVS，不会在接口中明文回传。</div>"
    "</div>"
    "<script>"
    "const streamUrl='/stream';"
    "const img=document.getElementById('stream');"
    "const toggleBtn=document.getElementById('toggleBtn');"
    "const bleBadge=document.getElementById('bleBadge');"
    "const bleMeta=document.getElementById('bleMeta');"
    "const bleMsg=document.getElementById('bleMsg');"
    "const unlockBtn=document.getElementById('unlockBtn');"
    "const wakeBtn=document.getElementById('wakeBtn');"
    "const pwdInput=document.getElementById('pwdInput');"
    "const wakeMsEl=document.getElementById('wakeMs');"
    "const keyMsEl=document.getElementById('keyMs');"
    "const clearPreEl=document.getElementById('clearPre');"
    "let streaming=false,vflip=1,hmirror=0,cfgLoaded=false;"
    "function setMsg(text,cls){bleMsg.textContent=text;bleMsg.className='msg'+(cls?' '+cls:'');}"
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
    "async function postJson(url,body){"
    "const r=await fetch(url,{method:'POST',headers:{'Content-Type':'application/json'},body:body?JSON.stringify(body):'{}'});"
    "let d={};try{d=await r.json();}catch(e){}return {ok:r.ok,status:r.status,data:d};}"
    "document.getElementById('togglePwdBtn').onclick=e=>{"
    "const show=pwdInput.type==='password';pwdInput.type=show?'text':'password';e.target.textContent=show?'隐藏':'显示';};"
    "document.getElementById('savePwdBtn').onclick=async()=>{"
    "const pwd=pwdInput.value;if(!pwd){setMsg('请先输入密码','err');return;}"
    "const res=await postJson('/ble/password',{password:pwd});"
    "if(res.ok){pwdInput.value='';setMsg(`密码已保存（${res.data.password_len} 位）`,'ok');refreshStatus();}"
    "else{setMsg(res.data.error||'保存失败（仅支持可打印 ASCII 字符）','err');}};"
    "document.getElementById('clearPwdBtn').onclick=async()=>{"
    "if(!confirm('确定清除已保存的 Mac 锁屏密码？'))return;"
    "const res=await postJson('/ble/password/clear');"
    "if(res.ok){setMsg('已清除保存的密码','ok');refreshStatus();}else{setMsg('清除失败','err');}};"
    "document.getElementById('saveCfgBtn').onclick=async()=>{"
    "const res=await postJson('/ble/config',{wake_delay_ms:Number(wakeMsEl.value),key_delay_ms:Number(keyMsEl.value),clear_before_type:clearPreEl.checked});"
    "if(res.ok){setMsg('时序设置已保存','ok');refreshStatus();}else{setMsg(res.data.error||'参数超出范围','err');}};"
    "unlockBtn.onclick=async()=>{"
    "setMsg('正在通过蓝牙唤醒 Mac 并输入密码...','');"
    "const res=await postJson('/ble/unlock');"
    "if(res.ok){setMsg('已开始唤醒并输入密码，请稍候查看画面','ok');setTimeout(refreshStatus,800);}"
    "else{setMsg(res.data.error||'触发解锁失败','err');}};"
    "wakeBtn.onclick=async()=>{"
    "setMsg('正在发送唤醒按键...','');"
    "const res=await postJson('/ble/wake');"
    "if(res.ok){setMsg('已发送唤醒按键','ok');setTimeout(refreshStatus,600);}"
    "else{setMsg(res.data.error||'唤醒失败','err');}};"
    "document.getElementById('clearBondsBtn').onclick=async()=>{"
    "if(!confirm('将断开当前蓝牙连接并清除已保存的配对信息，之后需在 Mac 蓝牙中重新配对。继续？'))return;"
    "const res=await postJson('/ble/clear_bonds');"
    "if(res.ok){setMsg('已清除配对并重新开始广播','ok');setTimeout(refreshStatus,800);}else{setMsg('清除配对失败','err');}};"
    "async function refreshStatus(){"
    "try{const r=await fetch('/status');const d=await r.json();"
    "document.getElementById('sensor').textContent=`${d.sensor} | ${d.fps} fps`;"
    "document.getElementById('sizeSel').value=String(d.framesize);"
    "qr.value=d.quality;qv.textContent=d.quality;vflip=d.vflip;hmirror=d.hmirror;"
    "const via=location.protocol==='https:'?`EspHub ${location.host}`:`LAN ${d.ip}`;"
    "document.getElementById('meta').textContent=`${via} | Viewers ${d.viewers} | RSSI ${d.rssi} dBm | PSRAM ${Math.round(d.free_psram/1024)} KB`;"
    "if(d.ble){const b=d.ble;"
    "if(!b.ready){bleBadge.textContent='BLE 未就绪';bleBadge.className='badge err';}"
    "else if(b.connected&&b.encrypted){bleBadge.textContent='已连接 · 已加密';bleBadge.className='badge ok';}"
    "else if(b.connected){bleBadge.textContent='已连接（等待加密）';bleBadge.className='badge warn';}"
    "else if(b.advertising){bleBadge.textContent='广播中 · 等待 Mac 配对';bleBadge.className='badge';}"
    "else{bleBadge.textContent='未连接';bleBadge.className='badge warn';}"
    "const pwdTxt=b.password_set?`已保存(${b.password_len}位)`:'未设置';"
    "const capsTxt=b.caps_lock?' | ⚠ CapsLock 开启':'';"
    "bleMeta.textContent=`蓝牙名: ${b.name} | 已配对: ${b.bonds} | 密码: ${pwdTxt} | 状态: ${b.last_result}${capsTxt}`;"
    "unlockBtn.disabled=!(b.ready&&b.connected&&b.password_set&&!b.busy);"
    "wakeBtn.disabled=!(b.ready&&b.connected&&!b.busy);"
    "if(!cfgLoaded){wakeMsEl.value=b.wake_delay_ms;keyMsEl.value=b.key_delay_ms;clearPreEl.checked=!!b.clear_before_type;cfgLoaded=true;}"
    "}"
    "}catch(e){}}"
    "setStream(true);refreshStatus();setInterval(refreshStatus,2500);"
    "</script></body></html>";

static esp_err_t index_handler(httpd_req_t *req)
{
    httpd_resp_set_type(req, "text/html");
    return httpd_resp_send(req, INDEX_HTML, HTTPD_RESP_USE_STRLEN);
}

static esp_err_t send_json(httpd_req_t *req, const char *status, const char *json)
{
    if (status) {
        httpd_resp_set_status(req, status);
    }
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");
    return httpd_resp_send(req, json, HTTPD_RESP_USE_STRLEN);
}

static bool read_req_body(httpd_req_t *req, char *buf, size_t max_len)
{
    if (!req || !buf || max_len < 2 || req->content_len == 0 || req->content_len >= max_len) {
        return false;
    }
    size_t received = 0;
    while (received < req->content_len) {
        int ret = httpd_req_recv(req, buf + received, req->content_len - received);
        if (ret <= 0) {
            if (ret == HTTPD_SOCK_ERR_TIMEOUT) {
                continue;
            }
            return false;
        }
        received += (size_t)ret;
    }
    buf[received] = '\0';
    return true;
}

static esp_err_t status_handler(httpd_req_t *req)
{
    char json[1024];
    format_status_json(json, sizeof(json));
    return send_json(req, NULL, json);
}

static esp_err_t ble_password_handler(httpd_req_t *req)
{
    char body[512];
    if (!read_req_body(req, body, sizeof(body))) {
        return send_json(req, "400 Bad Request", "{\"ok\":false,\"error\":\"Invalid request body\"}");
    }

    cJSON *root = cJSON_Parse(body);
    memset(body, 0, sizeof(body));
    if (!root) {
        return send_json(req, "400 Bad Request", "{\"ok\":false,\"error\":\"Invalid JSON\"}");
    }

    cJSON *pwd = cJSON_GetObjectItemCaseSensitive(root, "password");
    if (!cJSON_IsString(pwd) || !pwd->valuestring) {
        cJSON_Delete(root);
        return send_json(req, "400 Bad Request", "{\"ok\":false,\"error\":\"Missing password field\"}");
    }

    esp_err_t err = ble_keyboard_set_password(pwd->valuestring);
    size_t saved_len = strlen(pwd->valuestring);
    memset(pwd->valuestring, 0, saved_len);
    cJSON_Delete(root);

    if (err == ESP_ERR_INVALID_ARG) {
        return send_json(req, "400 Bad Request",
                         "{\"ok\":false,\"error\":\"Password must be 1-127 printable ASCII characters\"}");
    }
    if (err != ESP_OK) {
        return send_json(req, "500 Internal Server Error",
                         "{\"ok\":false,\"error\":\"Failed to save password to NVS\"}");
    }

    char resp[96];
    snprintf(resp, sizeof(resp), "{\"ok\":true,\"password_set\":true,\"password_len\":%zu}", saved_len);
    return send_json(req, NULL, resp);
}

static esp_err_t ble_password_clear_handler(httpd_req_t *req)
{
    esp_err_t err = ble_keyboard_clear_password();
    if (err != ESP_OK) {
        return send_json(req, "500 Internal Server Error", "{\"ok\":false,\"error\":\"Failed to clear password\"}");
    }
    return send_json(req, NULL, "{\"ok\":true,\"password_set\":false,\"password_len\":0}");
}

static esp_err_t ble_config_handler(httpd_req_t *req)
{
    char body[256];
    if (!read_req_body(req, body, sizeof(body))) {
        return send_json(req, "400 Bad Request", "{\"ok\":false,\"error\":\"Invalid request body\"}");
    }

    cJSON *root = cJSON_Parse(body);
    if (!root) {
        return send_json(req, "400 Bad Request", "{\"ok\":false,\"error\":\"Invalid JSON\"}");
    }

    ble_keyboard_status_t cur = {0};
    ble_keyboard_get_status(&cur);
    uint16_t wake_ms = cur.wake_delay_ms ? cur.wake_delay_ms : BLE_KB_WAKE_MS_DEFAULT;
    uint16_t key_ms = cur.key_delay_ms ? cur.key_delay_ms : BLE_KB_KEY_MS_DEFAULT;
    bool clear_pre = cur.clear_before_type;

    cJSON *j_wake = cJSON_GetObjectItemCaseSensitive(root, "wake_delay_ms");
    if (cJSON_IsNumber(j_wake)) {
        if (j_wake->valueint < BLE_KB_WAKE_MS_MIN || j_wake->valueint > BLE_KB_WAKE_MS_MAX) {
            cJSON_Delete(root);
            return send_json(req, "400 Bad Request", "{\"ok\":false,\"error\":\"wake_delay_ms must be 200-10000\"}");
        }
        wake_ms = (uint16_t)j_wake->valueint;
    }

    cJSON *j_key = cJSON_GetObjectItemCaseSensitive(root, "key_delay_ms");
    if (cJSON_IsNumber(j_key)) {
        if (j_key->valueint < BLE_KB_KEY_MS_MIN || j_key->valueint > BLE_KB_KEY_MS_MAX) {
            cJSON_Delete(root);
            return send_json(req, "400 Bad Request", "{\"ok\":false,\"error\":\"key_delay_ms must be 10-200\"}");
        }
        key_ms = (uint16_t)j_key->valueint;
    }

    cJSON *j_clr = cJSON_GetObjectItemCaseSensitive(root, "clear_before_type");
    if (cJSON_IsBool(j_clr)) {
        clear_pre = cJSON_IsTrue(j_clr);
    }

    cJSON_Delete(root);

    esp_err_t err = ble_keyboard_set_config(wake_ms, key_ms, clear_pre);
    if (err != ESP_OK) {
        return send_json(req, "500 Internal Server Error", "{\"ok\":false,\"error\":\"Failed to save config\"}");
    }
    return send_json(req, NULL, "{\"ok\":true}");
}

static esp_err_t ble_unlock_handler(httpd_req_t *req)
{
    esp_err_t err = ble_keyboard_trigger_unlock();
    if (err == ESP_OK) {
        return send_json(req, NULL, "{\"ok\":true,\"status\":\"unlocking\"}");
    }
    if (err == ESP_ERR_NOT_FOUND) {
        return send_json(req, "400 Bad Request", "{\"ok\":false,\"error\":\"请先保存 Mac 锁屏密码\"}");
    }
    if (err == ESP_ERR_TIMEOUT) {
        return send_json(req, "409 Conflict", "{\"ok\":false,\"error\":\"正在执行蓝牙输入，请稍候\"}");
    }
    return send_json(req, "409 Conflict", "{\"ok\":false,\"error\":\"蓝牙键盘尚未连接到 Mac\"}");
}

static esp_err_t ble_wake_handler(httpd_req_t *req)
{
    esp_err_t err = ble_keyboard_trigger_wake();
    if (err == ESP_OK) {
        return send_json(req, NULL, "{\"ok\":true,\"status\":\"waking\"}");
    }
    if (err == ESP_ERR_TIMEOUT) {
        return send_json(req, "409 Conflict", "{\"ok\":false,\"error\":\"正在执行蓝牙输入，请稍候\"}");
    }
    return send_json(req, "409 Conflict", "{\"ok\":false,\"error\":\"蓝牙键盘尚未连接到 Mac\"}");
}

static esp_err_t ble_clear_bonds_handler(httpd_req_t *req)
{
    esp_err_t err = ble_keyboard_clear_bonds();
    if (err != ESP_OK) {
        return send_json(req, "500 Internal Server Error", "{\"ok\":false,\"error\":\"Failed to clear BLE bonds\"}");
    }
    return send_json(req, NULL, "{\"ok\":true}");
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
    cfg.max_open_sockets = 12;
    cfg.max_uri_handlers = 16;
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
        {.uri = "/ble/password", .method = HTTP_POST, .handler = ble_password_handler},
        {.uri = "/ble/password/clear", .method = HTTP_POST, .handler = ble_password_clear_handler},
        {.uri = "/ble/config", .method = HTTP_POST, .handler = ble_config_handler},
        {.uri = "/ble/unlock", .method = HTTP_POST, .handler = ble_unlock_handler},
        {.uri = "/ble/wake", .method = HTTP_POST, .handler = ble_wake_handler},
        {.uri = "/ble/clear_bonds", .method = HTTP_POST, .handler = ble_clear_bonds_handler},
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

static int cmd_ble_unlock(int argc, char **argv, eh_out_t *out)
{
    (void)argc;
    (void)argv;
    esp_err_t err = ble_keyboard_trigger_unlock();
    if (err == ESP_OK) {
        eh_outf(out, "unlocking\n");
        return 0;
    }
    eh_outf(out, "unlock failed: %s\n", esp_err_to_name(err));
    return 1;
}

static int cmd_ble_wake(int argc, char **argv, eh_out_t *out)
{
    (void)argc;
    (void)argv;
    esp_err_t err = ble_keyboard_trigger_wake();
    if (err == ESP_OK) {
        eh_outf(out, "waking\n");
        return 0;
    }
    eh_outf(out, "wake failed: %s\n", esp_err_to_name(err));
    return 1;
}

static void handle_eh_message(const char *msg)
{
    cJSON *root = cJSON_Parse(msg);
    if (root) {
        /* EspHub wraps payload in {"id":...,"payload":...} or delivers raw object. */
        cJSON *payload = cJSON_GetObjectItemCaseSensitive(root, "payload");
        cJSON *obj = cJSON_IsObject(payload) ? payload : root;
        cJSON *act = cJSON_GetObjectItemCaseSensitive(obj, "action");
        if (cJSON_IsString(act) && act->valuestring) {
            if (strcmp(act->valuestring, "unlock") == 0) {
                ble_keyboard_trigger_unlock();
            } else if (strcmp(act->valuestring, "wake") == 0) {
                ble_keyboard_trigger_wake();
            } else if (strcmp(act->valuestring, "clear_bonds") == 0) {
                ble_keyboard_clear_bonds();
            }
        }
        cJSON_Delete(root);
    }

    char json[1024];
    format_status_json(json, sizeof(json));
    eh_message_send(json, NULL);
}

void atoms3r_cam_stream_start(void)
{
    s_cam_mutex = xSemaphoreCreateMutex();
    s_stream_slots = xSemaphoreCreateCounting(MAX_MJPEG_STREAMS, MAX_MJPEG_STREAMS);
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, &on_got_ip, NULL));

    if (init_camera() != ESP_OK) {
        ESP_LOGE(TAG, "Camera init failed; HTTP server will still serve /status for diagnostics");
    }

    esp_err_t ble_err = ble_keyboard_init();
    if (ble_err != ESP_OK) {
        ESP_LOGE(TAG, "BLE keyboard init failed: %s", esp_err_to_name(ble_err));
    }

    eh_cmd_register("unlock", "Wake Mac and type saved lock-screen password via BLE HID", cmd_ble_unlock);
    eh_cmd_register("wake", "Send BLE HID wake pulse to Mac", cmd_ble_wake);

    while (true) {
        check_existing_ip();
        if (s_ip_ready && !s_servers_started) {
            start_http_servers();
        }
        if (s_ip_ready && !s_announced && eh_connected()) {
            char json[1024];
            format_status_json(json, sizeof(json));
            eh_event("camera_ready", json);
            s_announced = true;
            ESP_LOGI(TAG, "Announced camera_ready to EspHub: %s", json);
        }

        char *msg = eh_message_receive();
        if (msg) {
            handle_eh_message(msg);
            free(msg);
        }

        vTaskDelay(pdMS_TO_TICKS(200));
    }
}
