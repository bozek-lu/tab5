#include "remote.h"

#include "creds.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "bsp/m5stack_tab5.h"
#include "config.h"
#include "esp_app_desc.h"
#include "esp_heap_caps.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "lvgl.h"
#include "battery.h"
#include "offline.h"
#include "orient.h"
#include "piano.h"
#include "power.h"
#include "cJSON.h"
#include "camera.h"
#include "jpegenc.h"
#include "sdcard.h"
#include "talk.h"
#include <math.h>
#include "ui.h"

#include <dirent.h>
#include <sys/stat.h>
#include "lwip/inet.h"
#include "esp_crt_bundle.h"
#include "esp_https_ota.h"
#include "crash.h"
#include "events.h"
#include "lwip/sockets.h"

static const char *TAG = "remote";

/* ---------- log ring buffer ---------- */

#define LOG_RING_SIZE (48 * 1024)
static char *s_ring;
static size_t s_ring_head;
static bool s_ring_full;
static portMUX_TYPE s_ring_lock = portMUX_INITIALIZER_UNLOCKED;
static vprintf_like_t s_orig_vprintf;

static int log_vprintf(const char *fmt, va_list ap)
{
	char line[320];
	va_list copy;
	va_copy(copy, ap);
	int n = vsnprintf(line, sizeof line, fmt, copy);
	va_end(copy);
	if (n > 0 && s_ring) {
		if (n >= (int)sizeof line) {
			n = sizeof line - 1;
		}
		portENTER_CRITICAL_SAFE(&s_ring_lock);
		for (int i = 0; i < n; i++) {
			s_ring[s_ring_head++] = line[i];
			if (s_ring_head == LOG_RING_SIZE) {
				s_ring_head = 0;
				s_ring_full = true;
			}
		}
		portEXIT_CRITICAL_SAFE(&s_ring_lock);
		crash_log(line, n); /* survives a crash; the ring above does not */
	}
	return s_orig_vprintf(fmt, ap);
}

void remote_log_init(void)
{
	s_ring = heap_caps_malloc(LOG_RING_SIZE, MALLOC_CAP_SPIRAM);
	s_orig_vprintf = esp_log_set_vprintf(log_vprintf);
}

/* ---------- helpers ---------- */

static int query_int(httpd_req_t *req, const char *key, int fallback, char *raw, size_t raw_size)
{
	char q[96], val[16];
	if (httpd_req_get_url_query_str(req, q, sizeof q) != ESP_OK ||
	    httpd_query_key_value(q, key, val, sizeof val) != ESP_OK) {
		return fallback;
	}
	if (raw) {
		strlcpy(raw, val, raw_size);
	}
	return atoi(val);
}

static esp_err_t send_text(httpd_req_t *req, const char *text)
{
	httpd_resp_set_type(req, "text/plain; charset=utf-8");
	return httpd_resp_sendstr(req, text);
}

/* ---------- handlers ---------- */

extern const char index_html_start[] asm("_binary_index_html_start");

static esp_err_t info_get(httpd_req_t *req)
{
	/* A browser gets the control page (web/index.html), scripts get plain text */
	char accept[128] = "";
	httpd_req_get_hdr_value_str(req, "Accept", accept, sizeof accept);
	if (strstr(accept, "text/html")) {
		httpd_resp_set_type(req, "text/html; charset=utf-8");
		return httpd_resp_sendstr(req, index_html_start);
	}
	const esp_app_desc_t *app = esp_app_get_description();
	const esp_partition_t *part = esp_ota_get_running_partition();
	esp_ota_img_states_t state = ESP_OTA_IMG_UNDEFINED;
	esp_ota_get_state_partition(part, &state);
	wifi_ap_record_t ap = {0};
	int rssi = esp_wifi_sta_get_ap_info(&ap) == ESP_OK ? ap.rssi : 0;
	char *out = malloc(1024);
	if (!out) {
		return ESP_FAIL;
	}
	snprintf(out, 1024,
	         "tab5 %s (built %s %s)\npartition %s%s\nuptime %lld s\nheap free %u, internal %u, largest internal %u\n"
	         "wifi rssi %d dBm\nrotation %d deg%s\nview %s\nota %s\n",
	         app->version, app->date, app->time, part->label,
	         state == ESP_OTA_IMG_PENDING_VERIFY ? " (pending verify)" : "", esp_timer_get_time() / 1000000,
	         (unsigned)esp_get_free_heap_size(), (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
	         (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL), rssi, ui_rotation_deg(),
	         ui_rotation_forced() ? " (forced)" : " (auto)", ui_view_name(), strlen(creds_ota_token()) ? "enabled" : "off (no OTA_TOKEN)");
	size_t n = strlen(out);
	batt_info_t b = battery_info();
	char bt[64];
	battery_text(&b, bt, sizeof bt);
	n += snprintf(out + n, 1024 - n, "battery %s (%.2f V, %+.0f mA)\n", bt, b.volts, b.ma);
	n += snprintf(out + n, 1024 - n, "camera %s\n",
	              camera_blocked() ? "locked on the Tab5 (only the Tab5 can unlock it)"
	              : camera_live()  ? "on: someone is watching"
	                               : "unlocked (GET /camera.mjpg)");
	sdcard_status(out + n, 1024 - n);
	esp_err_t err = send_text(req, out);
	free(out);
	return err;
}

/* GET /screenshot.jpg: full-size JPEG from the P4's hardware encoder (~50-100 KB instead of 2.7 MB) */
static esp_err_t screenshot_jpg_get(httpd_req_t *req)
{
	lv_draw_buf_t *snap = NULL;
	if (bsp_display_lock(3000)) { /* never forever: this task also serves updates */
		snap = ui_snapshot();
		bsp_display_unlock();
	}
	if (!snap) {
		httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "snapshot failed (memory?)");
		return ESP_FAIL;
	}
	uint32_t w = snap->header.w, h = snap->header.h, stride = snap->header.stride;
	size_t out_cap = 0;
	uint8_t *in = jpegenc_alloc_in(w * h * 3);
	uint8_t *out = jpegenc_alloc_out(512 * 1024, &out_cap);
	esp_err_t err = (in && out) ? ESP_OK : ESP_ERR_NO_MEM;
	if (err == ESP_OK) {
		for (uint32_t y = 0; y < h; y++) {
			memcpy(in + y * w * 3, snap->data + y * stride, w * 3);
		}
	}
	bsp_display_lock(0);
	lv_draw_buf_destroy(snap);
	bsp_display_unlock();
	uint32_t out_size = 0;
	if (err == ESP_OK) {
		const jpeg_encode_cfg_t cfg = {
			.width = w,
			.height = h,
			.src_type = JPEG_ENCODE_IN_FORMAT_RGB888,
			.sub_sample = JPEG_DOWN_SAMPLING_YUV420,
			.image_quality = query_int(req, "q", 80, NULL, 0),
		};
		err = jpegenc_encode(&cfg, in, w * h * 3, out, out_cap, &out_size);
	}
	free(in);
	if (err != ESP_OK) {
		free(out);
		httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, esp_err_to_name(err));
		return ESP_FAIL;
	}
	httpd_resp_set_type(req, "image/jpeg");
	httpd_resp_set_hdr(req, "Cache-Control", "no-store");
	err = httpd_resp_send(req, (const char *)out, out_size);
	free(out);
	return err;
}

/* The camera is open to the LAN and the tailnet (through homepi's proxy) without a key: only the
 * user's devices reach either. It can be blocked on the Tab5 itself, and the Tab5 covers its screen
 * in red while anyone watches. Returns false (and answers) when blocked. */
static bool camera_allowed(httpd_req_t *req)
{
	if (camera_blocked()) {
		httpd_resp_send_err(req, HTTPD_403_FORBIDDEN, "camera is locked on the Tab5 (it can only be unlocked there)");
		return false;
	}
	/* Who is watching. Only homepi is believed about it: its proxy passes the real address on in
	 * X-Forwarded-For, and Pandora (the bot, on homepi itself) names itself in X-Viewer. Anyone else gets
	 * their own address shown, so a made-up "Pandora" cannot watch without an alert. */
	char peer[48] = "", who[64] = "", fwd[48] = "", name[24] = "";
	struct sockaddr_storage addr;
	socklen_t len = sizeof addr;
	if (getpeername(httpd_req_to_sockfd(req), (struct sockaddr *)&addr, &len) == 0) {
		if (addr.ss_family == AF_INET) {
			inet_ntop(AF_INET, &((struct sockaddr_in *)&addr)->sin_addr, peer, sizeof peer);
		} else if (addr.ss_family == AF_INET6) {
			struct sockaddr_in6 *a6 = (struct sockaddr_in6 *)&addr;
			if (IN6_IS_ADDR_V4MAPPED(&a6->sin6_addr)) {
				inet_ntop(AF_INET, &a6->sin6_addr.un.u32_addr[3], peer, sizeof peer);
			} else {
				inet_ntop(AF_INET6, &a6->sin6_addr, peer, sizeof peer);
			}
		}
	}
	bool from_homepi = strcmp(peer, creds_homepi()) == 0;
	if (from_homepi && httpd_req_get_hdr_value_str(req, "X-Forwarded-For", fwd, sizeof fwd) == ESP_OK && fwd[0]) {
		char *comma = strchr(fwd, ',');
		if (comma) {
			*comma = 0;
		}
		snprintf(who, sizeof who, "%s (%s)", fwd, strncmp(fwd, "100.", 4) == 0 ? "Tailscale" : "through homepi");
	} else if (from_homepi && httpd_req_get_hdr_value_str(req, "X-Viewer", name, sizeof name) == ESP_OK && name[0]) {
		for (char *c = name; *c; c++) {
			if (!((*c >= 'A' && *c <= 'Z') || (*c >= 'a' && *c <= 'z') || (*c >= '0' && *c <= '9') || *c == ' ')) {
				*c = '_';
			}
		}
		snprintf(who, sizeof who, "%s (homepi)", name);
	} else {
		snprintf(who, sizeof who, "%s", peer);
	}
	camera_set_viewer(who);
	return true;
}

#define CAM_OUT_SIZE (1024 * 1024) /* a 1600x1200 photo at quality 92 is up to ~700 KB */

/* GET /camera.jpg: one photo (the first frames are skipped while exposure settles) */
static esp_err_t camera_jpg_get(httpd_req_t *req)
{
	if (!camera_allowed(req)) {
		return ESP_FAIL;
	}
	size_t cap = 0;
	uint8_t *out = jpegenc_alloc_out(CAM_OUT_SIZE, &cap);
	esp_err_t err = out ? camera_acquire() : ESP_ERR_NO_MEM;
	uint32_t size = 0;
	if (err == ESP_OK) {
		for (int i = 0; i < 15 && err == ESP_OK; i++) {
			err = camera_jpeg(out, cap, &size, query_int(req, "q", 92, NULL, 0), ui_rotation_deg());
		}
		camera_release();
	}
	if (err != ESP_OK) {
		free(out);
		httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, esp_err_to_name(err));
		return ESP_FAIL;
	}
	httpd_resp_set_type(req, "image/jpeg");
	httpd_resp_set_hdr(req, "Cache-Control", "no-store");
	err = httpd_resp_send(req, (const char *)out, size);
	free(out);
	return err;
}

/* GET /camera.mjpg: live MJPEG (about 10 frames a second), streamed from its own task so the
 * web server stays free for other requests. One viewer at a time. */
static volatile bool s_cam_streaming;

static void camera_stream_task(void *arg)
{
	httpd_req_t *req = arg;
	size_t cap = 0;
	uint8_t *out = jpegenc_alloc_out(CAM_OUT_SIZE, &cap);
	esp_err_t err = out ? camera_acquire() : ESP_ERR_NO_MEM;
	if (err == ESP_OK) {
		ESP_LOGI(TAG, "camera stream started");
		httpd_resp_set_type(req, "multipart/x-mixed-replace;boundary=tab5frame");
		httpd_resp_set_hdr(req, "Cache-Control", "no-store");
		int quality = query_int(req, "q", 70, NULL, 0);
		char part[96];
		while (err == ESP_OK) {
			int64_t t0 = esp_timer_get_time();
			uint32_t size = 0;
			err = camera_jpeg(out, cap, &size, quality, ui_rotation_deg());
			if (err == ESP_OK) {
				int n = snprintf(part, sizeof part,
				                 "\r\n--tab5frame\r\nContent-Type: image/jpeg\r\nContent-Length: %lu\r\n\r\n",
				                 (unsigned long)size);
				err = httpd_resp_send_chunk(req, part, n);
			}
			if (err == ESP_OK) {
				err = httpd_resp_send_chunk(req, (const char *)out, size);
			}
			if (err == ESP_OK && camera_blocked()) {
				err = ESP_ERR_NOT_ALLOWED; /* locked on the Tab5 while streaming */
			}
			int64_t left = 100000 - (esp_timer_get_time() - t0);
			if (left > 0) {
				vTaskDelay(pdMS_TO_TICKS(left / 1000 + 1));
			}
		}
		camera_release();
		ESP_LOGI(TAG, "camera stream ended (%s)", esp_err_to_name(err));
	} else {
		httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, esp_err_to_name(err));
	}
	free(out);
	s_cam_streaming = false;
	httpd_req_async_handler_complete(req);
	vTaskDelete(NULL);
}

static esp_err_t camera_mjpg_get(httpd_req_t *req)
{
	if (!camera_allowed(req)) {
		return ESP_FAIL;
	}
	if (s_cam_streaming) {
		httpd_resp_set_status(req, "409 Conflict");
		return send_text(req, "someone is already watching\n");
	}
	httpd_req_t *copy = NULL;
	if (httpd_req_async_handler_begin(req, &copy) != ESP_OK) {
		return ESP_FAIL;
	}
	s_cam_streaming = true;
	if (xTaskCreate(camera_stream_task, "cam_stream", 6144, copy, 4, NULL) != pdPASS) {
		s_cam_streaming = false;
		httpd_req_async_handler_complete(copy);
		return ESP_FAIL;
	}
	return ESP_OK;
}

/* POST /update state (below) */
static volatile bool s_updating;
static int64_t s_update_at;

/* GET /status.json: machine-readable state for homepi (pi_status.py) and other devices */
static esp_err_t status_json_get(httpd_req_t *req)
{
	const esp_app_desc_t *app = esp_app_get_description();
	wifi_ap_record_t ap = {0};
	int rssi = esp_wifi_sta_get_ap_info(&ap) == ESP_OK ? ap.rssi : 0;
	batt_info_t b = battery_info();
	static const char *bstate[] = {"unknown", "none", "discharging", "charging", "full"};
	char btext[64], sd[160];
	battery_text(&b, btext, sizeof btext);
	sdcard_status(sd, sizeof sd);
	sd[strcspn(sd, "\n")] = '\0';

	cJSON *j = cJSON_CreateObject();
	cJSON_AddStringToObject(j, "version", app->version);
	cJSON_AddNumberToObject(j, "uptime_s", (double)(esp_timer_get_time() / 1000000));
	cJSON_AddNumberToObject(j, "rssi", rssi);
	cJSON_AddNumberToObject(j, "rotation", ui_rotation_deg());
	cJSON_AddStringToObject(j, "view", ui_view_name());
	cJSON_AddNumberToObject(j, "heap_internal", heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
	cJSON *bj = cJSON_AddObjectToObject(j, "battery");
	cJSON_AddStringToObject(bj, "state", bstate[b.state]);
	cJSON_AddStringToObject(bj, "text", btext);
	cJSON_AddNumberToObject(bj, "percent", b.percent);
	cJSON_AddNumberToObject(bj, "minutes", b.minutes);
	cJSON_AddNumberToObject(bj, "volts", roundf(b.volts * 100) / 100);
	cJSON_AddNumberToObject(bj, "ma", roundf(b.ma));
	cJSON_AddNumberToObject(bj, "mah_left", roundf(b.mah_left));
	cJSON_AddNumberToObject(bj, "ma_7min", roundf(b.ma_long));
	cJSON_AddNumberToObject(bj, "limit", b.limit);
	cJSON_AddBoolToObject(bj, "paused", b.paused);
	cJSON *loads = cJSON_AddArrayToObject(bj, "loads"); /* average draw per condition, measured on battery */
	batt_load_t ld[BATT_LOADS];
	for (int i = 0, n = battery_loads(ld); i < n; i++) {
		cJSON *l = cJSON_CreateObject();
		cJSON_AddNumberToObject(l, "brightness", ld[i].brightness);
		cJSON_AddBoolToObject(l, "camera", ld[i].camera);
		cJSON_AddNumberToObject(l, "ma", roundf(ld[i].ma));
		cJSON_AddNumberToObject(l, "seconds", ld[i].samples * 2);
		cJSON_AddNumberToObject(l, "hours_full", roundf(battery_hours_at(ld[i].ma) * 10) / 10);
		cJSON_AddItemToArray(loads, l);
	}
	cJSON_AddStringToObject(j, "sd", sd);
	cJSON_AddBoolToObject(j, "camera_live", camera_live());
	cJSON_AddBoolToObject(j, "screen_off", ui_screen_dark());
	float ax, ay, az;
	orient_accel(&ax, &ay, &az);
	cJSON_AddBoolToObject(j, "face_down", orient_face_down());
	cJSON_AddStringToObject(j, "homepi", ui_homepi_state());
	cJSON_AddBoolToObject(j, "reminder", ui_reminder_shown());
	cJSON_AddNumberToObject(j, "songs_on_card", offline_song_count());
	cJSON_AddNumberToObject(j, "accel_z", roundf(az * 100) / 100);
	cJSON_AddNumberToObject(j, "cpu_mhz", power_cpu_mhz());
	cJSON_AddStringToObject(j, "wifi_power_save", power_wifi_ps());
	cJSON_AddBoolToObject(j, "camera_blocked", camera_blocked());
	talk_info_t tk = talk_info();
	cJSON *tj = cJSON_AddObjectToObject(j, "talk");
	cJSON_AddBoolToObject(tj, "connected", tk.connected);
	cJSON_AddBoolToObject(tj, "mic", tk.mic);
	cJSON_AddBoolToObject(tj, "do_not_disturb", tk.off || tk.quiet);
	cJSON_AddNumberToObject(tj, "volume", tk.volume);
	piano_info_t pn = piano_info();
	cJSON *pj = cJSON_AddObjectToObject(j, "piano");
	cJSON_AddBoolToObject(pj, "open", pn.open);
	cJSON_AddBoolToObject(pj, "connected", pn.connected);
	cJSON_AddBoolToObject(pj, "recording", pn.recording);
	cJSON_AddNumberToObject(pj, "notes", pn.notes);
	cJSON_AddNumberToObject(j, "events_last", events_last());
	cJSON_AddBoolToObject(j, "updating", s_updating);
	char *s = cJSON_PrintUnformatted(j);
	cJSON_Delete(j);
	if (!s) {
		return ESP_FAIL;
	}
	httpd_resp_set_type(req, "application/json");
	esp_err_t err = httpd_resp_sendstr(req, s);
	cJSON_free(s);
	return err;
}

/* Same token as OTA, for anything that changes the device */
static bool token_ok(httpd_req_t *req)
{
	char token[80] = "";
	if (strlen(creds_ota_token()) == 0 || httpd_req_get_hdr_value_str(req, "X-Token", token, sizeof token) != ESP_OK ||
	    strcmp(token, creds_ota_token()) != 0) {
		httpd_resp_send_err(req, HTTPD_403_FORBIDDEN, "bad token");
		return false;
	}
	return true;
}

static void restart_cb(void *arg)
{
	esp_restart();
}

static void restart_soon(void)
{
	const esp_timer_create_args_t t = {.callback = restart_cb, .name = "restart"};
	esp_timer_handle_t h;
	if (esp_timer_create(&t, &h) == ESP_OK) {
		esp_timer_start_once(h, 1000 * 1000);
	}
}

/* GET /events.json?after=N: events newer than N (homepi polls it for alerts and the notifications panel) */
static esp_err_t events_get(httpd_req_t *req)
{
	char *json = events_json((uint32_t)query_int(req, "after", 0, NULL, 0));
	if (!json) {
		httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "no memory");
		return ESP_FAIL;
	}
	httpd_resp_set_type(req, "application/json");
	httpd_resp_set_hdr(req, "Cache-Control", "no-store");
	esp_err_t err = httpd_resp_sendstr(req, json);
	free(json);
	return err;
}

/* POST /update: install the latest official build (GitHub release, over HTTPS) and restart. No key:
 * it can only install that build, never something sent to it. homepi calls it at night when the
 * release is newer, and Pandora on /tab5 update. A build that does not get online rolls back. */

static void update_task(void *arg)
{
	events_add("update_started", "Installing the latest release from GitHub");
	esp_http_client_config_t http = {
		.url = FIRMWARE_URL,
		.crt_bundle_attach = esp_crt_bundle_attach,
		.timeout_ms = 30000,
		.buffer_size = 4096,
		.buffer_size_tx = 4096, /* GitHub redirects to a long signed download address */
		.keep_alive_enable = true,
	};
	esp_https_ota_config_t cfg = {.http_config = &http};
	esp_err_t err = esp_https_ota(&cfg);
	if (err == ESP_OK) {
		ESP_LOGW(TAG, "update installed, restarting");
		restart_soon(); /* the next start logs "updated" */
	} else {
		events_add("update_failed", "Update failed: %s", esp_err_to_name(err));
		s_updating = false;
	}
	vTaskDelete(NULL);
}

static esp_err_t update_post(httpd_req_t *req)
{
	if (s_updating) {
		httpd_resp_set_status(req, "409 Conflict");
		return send_text(req, "already updating\n");
	}
	if (s_update_at && esp_timer_get_time() - s_update_at < 5LL * 60 * 1000000) {
		httpd_resp_set_status(req, "429 Too Many Requests");
		return send_text(req, "an update was tried less than 5 minutes ago\n");
	}
	s_updating = true;
	s_update_at = esp_timer_get_time();
	if (xTaskCreate(update_task, "update", 8192, NULL, 5, NULL) != pdPASS) {
		s_updating = false;
		httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "no memory");
		return ESP_FAIL;
	}
	httpd_resp_set_status(req, "202 Accepted");
	return send_text(req, "updating from " FIRMWARE_URL "\n");
}

/* POST /sd/format (X-Token): restart and format the card if it cannot be mounted */
static esp_err_t sd_format_post(httpd_req_t *req)
{
	if (!token_ok(req)) {
		return ESP_FAIL;
	}
	if (sdcard_mounted()) {
		return send_text(req, "card already mounted; not formatting\n");
	}
	sdcard_request_format();
	restart_soon();
	return send_text(req, "restarting to format the card as FAT32\n");
}

/* GET /sd/<path>: a folder lists its entries (name<TAB>size, folders end in /), a file is sent as is.
 * Read-only. */
static esp_err_t sd_get(httpd_req_t *req)
{
	if (!sdcard_mounted()) {
		httpd_resp_set_status(req, "404 Not Found");
		return send_text(req, "no SD card\n");
	}
	const char *rel = req->uri + 3; /* after "/sd" */
	size_t len = strcspn(rel, "?");
	char path[256];
	if (len > sizeof path - 16 || strstr(rel, "..")) {
		httpd_resp_set_status(req, "400 Bad Request");
		return send_text(req, "bad path\n");
	}
	snprintf(path, sizeof path, "%s%.*s", BSP_SD_MOUNT_POINT, (int)len, rel);
	/* the saved dashboard data holds the budget (offline.c); FAT ignores case and trailing dots, so look for the name */
	if (strcasestr(path, "/" OFFLINE_DATA_NAME)) {
		httpd_resp_set_status(req, "403 Forbidden");
		return send_text(req, "private\n");
	}
	while (strlen(path) > strlen(BSP_SD_MOUNT_POINT) && path[strlen(path) - 1] == '/') {
		path[strlen(path) - 1] = '\0';
	}
	bool root = strcmp(path, BSP_SD_MOUNT_POINT) == 0;
	struct stat st = {0};
	if (!root && stat(path, &st) != 0) {
		httpd_resp_set_status(req, "404 Not Found");
		return send_text(req, "not found\n");
	}
	if (root || S_ISDIR(st.st_mode)) {
		DIR *dir = opendir(path);
		if (!dir) {
			httpd_resp_set_status(req, "500 Internal Server Error");
			return send_text(req, "cannot open folder\n");
		}
		httpd_resp_set_type(req, "text/plain; charset=utf-8");
		char line[300], full[520];
		struct dirent *e;
		while ((e = readdir(dir)) != NULL) {
			bool is_dir = e->d_type == DT_DIR;
			struct stat es;
			snprintf(full, sizeof full, "%s/%s", path, e->d_name);
			long size = (!is_dir && stat(full, &es) == 0) ? (long)es.st_size : 0;
			if (is_dir) {
				snprintf(line, sizeof line, "%s/\n", e->d_name);
			} else {
				snprintf(line, sizeof line, "%s\t%ld\n", e->d_name, size);
			}
			httpd_resp_sendstr_chunk(req, line);
		}
		closedir(dir);
		return httpd_resp_sendstr_chunk(req, NULL);
	}
	FILE *f = fopen(path, "rb");
	if (!f) {
		httpd_resp_set_status(req, "500 Internal Server Error");
		return send_text(req, "cannot open file\n");
	}
	httpd_resp_set_type(req, "application/octet-stream");
	char *buf = malloc(16 * 1024);
	esp_err_t err = buf ? ESP_OK : ESP_ERR_NO_MEM;
	size_t got;
	while (err == ESP_OK && (got = fread(buf, 1, 16 * 1024, f)) > 0) {
		err = httpd_resp_send_chunk(req, buf, got);
	}
	free(buf);
	fclose(f);
	return err == ESP_OK ? httpd_resp_send_chunk(req, NULL, 0) : err;
}

static esp_err_t log_get(httpd_req_t *req)
{
	char *copy = heap_caps_malloc(LOG_RING_SIZE + 1, MALLOC_CAP_SPIRAM);
	if (!copy) {
		return ESP_FAIL;
	}
	size_t len;
	portENTER_CRITICAL(&s_ring_lock);
	if (s_ring_full) {
		size_t tail = LOG_RING_SIZE - s_ring_head;
		memcpy(copy, s_ring + s_ring_head, tail);
		memcpy(copy + tail, s_ring, s_ring_head);
		len = LOG_RING_SIZE;
	} else {
		memcpy(copy, s_ring, s_ring_head);
		len = s_ring_head;
	}
	portEXIT_CRITICAL(&s_ring_lock);
	httpd_resp_set_type(req, "text/plain; charset=utf-8");
	esp_err_t err = httpd_resp_send(req, copy, len);
	free(copy);
	return err;
}

/* GET /crash: the newest crash report (crash.c); older ones under /sd/tab5/crashes/ */
static esp_err_t crash_get(httpd_req_t *req)
{
	char *report = crash_latest_report();
	if (!report) {
		return send_text(req, "No crash report: no crash or watchdog restart since the reports began.\n");
	}
	httpd_resp_set_type(req, "text/plain; charset=utf-8");
	esp_err_t err = httpd_resp_send(req, report, HTTPD_RESP_USE_STRLEN);
	free(report);
	return err;
}

/* POST /crash/test?kind=panic|spin|hang (X-Token): crash on purpose, to check the reports */
static esp_err_t crash_test_post(httpd_req_t *req)
{
	if (!token_ok(req)) {
		return ESP_FAIL;
	}
	char query[40] = "", kind[8] = "";
	httpd_req_get_url_query_str(req, query, sizeof query);
	httpd_query_key_value(query, "kind", kind, sizeof kind);
	if (strcmp(kind, "panic") != 0 && strcmp(kind, "spin") != 0 && strcmp(kind, "hang") != 0) {
		httpd_resp_set_status(req, "400 Bad Request");
		return send_text(req, "kind=panic, spin or hang\n");
	}
	crash_test(kind);
	return send_text(req, "crashing in half a second\n");
}

static void put16(uint8_t *p, uint16_t v)
{
	p[0] = v;
	p[1] = v >> 8;
}

static void put32(uint8_t *p, uint32_t v)
{
	put16(p, v);
	put16(p + 2, v >> 16);
}

static esp_err_t screenshot_get(httpd_req_t *req)
{
	lv_draw_buf_t *snap = NULL;
	if (bsp_display_lock(3000)) { /* never forever: this task also serves updates */
		snap = ui_snapshot();
		bsp_display_unlock();
	}
	if (!snap) {
		httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "snapshot failed (memory?)");
		return ESP_FAIL;
	}
	/* Half size unless ?full=1: a full 1280x720 BMP is 2.7 MB over the C6 link */
	int scale = query_int(req, "full", 0, NULL, 0) ? 1 : 2;
	uint32_t sw = snap->header.w, sh = snap->header.h, stride = snap->header.stride;
	uint32_t w = sw / scale, h = sh / scale;
	uint32_t row = (w * 3 + 3) & ~3u;
	uint8_t hdr[54] = {'B', 'M'};
	put32(hdr + 2, 54 + row * h);
	put32(hdr + 10, 54);
	put32(hdr + 14, 40);
	put32(hdr + 18, w);
	put32(hdr + 22, h); /* positive height: rows bottom-up */
	put16(hdr + 26, 1);
	put16(hdr + 28, 24);
	put32(hdr + 34, row * h);

	httpd_resp_set_type(req, "image/bmp");
	esp_err_t err = httpd_resp_send_chunk(req, (const char *)hdr, sizeof hdr);
	/* LVGL RGB888 is stored B, G, R: the same byte order as BMP */
	const size_t rows_per_chunk = 16;
	uint8_t *chunk = heap_caps_malloc(row * rows_per_chunk, MALLOC_CAP_SPIRAM);
	for (int32_t y = h - 1; err == ESP_OK && chunk && y >= 0;) {
		size_t n = 0;
		for (; n < rows_per_chunk && y >= 0; n++, y--) {
			const uint8_t *src = snap->data + (y * scale) * stride;
			uint8_t *dst = chunk + n * row;
			if (scale == 1) {
				memcpy(dst, src, w * 3);
			} else {
				for (uint32_t x = 0; x < w; x++) {
					memcpy(dst + x * 3, src + x * scale * 3, 3);
				}
			}
		}
		err = httpd_resp_send_chunk(req, (const char *)chunk, n * row);
	}
	free(chunk);
	bsp_display_lock(0);
	lv_draw_buf_destroy(snap);
	bsp_display_unlock();
	if (err == ESP_OK) {
		err = httpd_resp_send_chunk(req, NULL, 0);
	}
	return err;
}

static esp_err_t scroll_post(httpd_req_t *req)
{
	int dy = query_int(req, "dy", 0, NULL, 0);
	if (dy) {
		ui_scroll_by(dy);
	} else {
		ui_scroll_to(query_int(req, "y", 0, NULL, 0));
	}
	return send_text(req, "ok\n");
}

static esp_err_t rotate_post(httpd_req_t *req)
{
	char raw[16] = "";
	int deg = query_int(req, "deg", -1, raw, sizeof raw);
	if (strcmp(raw, "auto") == 0) {
		deg = -1;
	} else if (deg != 0 && deg != 90 && deg != 180 && deg != 270) {
		httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "deg=0|90|180|270|auto");
		return ESP_FAIL;
	}
	ui_force_rotation(deg);
	return send_text(req, "ok\n");
}

static esp_err_t view_post(httpd_req_t *req)
{
	char raw[16] = "", size[16] = "";
	query_int(req, "name", -1, raw, sizeof raw);
	query_int(req, "size", -1, size, sizeof size);
	if ((!*raw && !*size) || (*raw && !ui_set_view(raw)) || (*size && !ui_set_size(size))) {
		httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "name=bento|term|words|pandora, size=normal|big");
		return ESP_FAIL;
	}
	return send_text(req, "ok\n");
}

static esp_err_t ota_post(httpd_req_t *req)
{
	char token[80] = "";
	if (strlen(creds_ota_token()) == 0) {
		httpd_resp_send_err(req, HTTPD_403_FORBIDDEN, "OTA off: set OTA_TOKEN in secrets.h");
		return ESP_FAIL;
	}
	if (httpd_req_get_hdr_value_str(req, "X-Token", token, sizeof token) != ESP_OK || strcmp(token, creds_ota_token()) != 0) {
		httpd_resp_send_err(req, HTTPD_403_FORBIDDEN, "bad token");
		return ESP_FAIL;
	}
	const esp_partition_t *target = esp_ota_get_next_update_partition(NULL);
	if (!target || req->content_len < 1024 || req->content_len > target->size) {
		httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "bad image size");
		return ESP_FAIL;
	}
	ESP_LOGI(TAG, "OTA: %u bytes into %s", (unsigned)req->content_len, target->label);
	esp_ota_handle_t ota;
	if (esp_ota_begin(target, OTA_SIZE_UNKNOWN, &ota) != ESP_OK) {
		httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "ota begin failed");
		return ESP_FAIL;
	}
	char *buf = malloc(8192);
	size_t left = req->content_len;
	esp_err_t err = buf ? ESP_OK : ESP_ERR_NO_MEM;
	while (err == ESP_OK && left > 0) {
		int n = httpd_req_recv(req, buf, left < 8192 ? left : 8192);
		if (n == HTTPD_SOCK_ERR_TIMEOUT) {
			continue;
		}
		if (n <= 0) {
			err = ESP_FAIL;
			break;
		}
		err = esp_ota_write(ota, buf, n);
		left -= n;
	}
	free(buf);
	if (err != ESP_OK) {
		esp_ota_abort(ota);
		ESP_LOGE(TAG, "OTA: receive/write failed: %s", esp_err_to_name(err));
		httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "ota write failed");
		return ESP_FAIL;
	}
	err = esp_ota_end(ota);
	if (err == ESP_OK) {
		err = esp_ota_set_boot_partition(target);
	}
	if (err != ESP_OK) {
		ESP_LOGE(TAG, "OTA: image rejected: %s", esp_err_to_name(err));
		httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "image rejected (not a Tab5 build?)");
		return ESP_FAIL;
	}
	ESP_LOGI(TAG, "OTA: done, restarting into %s", target->label);
	send_text(req, "ok, restarting\n");
	static esp_timer_handle_t t;
	const esp_timer_create_args_t args = {.callback = restart_cb, .name = "ota-restart"};
	if (!t && esp_timer_create(&args, &t) == ESP_OK) {
		esp_timer_start_once(t, 1000 * 1000);
	}
	return ESP_OK;
}

/* POST /talk/connect: homepi asks us to join the walkie-talkie because someone opened its page. No key:
 * all it does is connect to homepi; the microphones open only for a finger on Talk. */
static esp_err_t talk_post(httpd_req_t *req)
{
	talk_wake();
	return send_text(req, "ok\n");
}

/* POST /refresh: homepi changed its reminders or Pandora sent something. No key and no content: all it does is read those. */
static esp_err_t refresh_post(httpd_req_t *req)
{
	homepi_poke();
	return send_text(req, "ok\n");
}

esp_err_t remote_start(void)
{
	httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
	cfg.stack_size = 8192;
	cfg.max_uri_handlers = 24;
	cfg.recv_wait_timeout = 30;
	cfg.send_wait_timeout = 30;
	cfg.lru_purge_enable = true;
	cfg.uri_match_fn = httpd_uri_match_wildcard;
	cfg.max_open_sockets = 6; /* leave sockets for fetching homepi data; one may hold a camera stream */
	httpd_handle_t server;
	esp_err_t err = httpd_start(&server, &cfg);
	if (err != ESP_OK) {
		ESP_LOGE(TAG, "web server did not start: %s", esp_err_to_name(err));
		return err;
	}
	const httpd_uri_t uris[] = {
		{.uri = "/", .method = HTTP_GET, .handler = info_get},
		{.uri = "/log", .method = HTTP_GET, .handler = log_get},
		{.uri = "/crash", .method = HTTP_GET, .handler = crash_get},
		{.uri = "/crash/test", .method = HTTP_POST, .handler = crash_test_post},
		{.uri = "/screenshot", .method = HTTP_GET, .handler = screenshot_get},
		{.uri = "/screenshot.jpg", .method = HTTP_GET, .handler = screenshot_jpg_get},
		{.uri = "/status.json", .method = HTTP_GET, .handler = status_json_get},
		{.uri = "/camera.jpg", .method = HTTP_GET, .handler = camera_jpg_get},
		{.uri = "/camera.mjpg", .method = HTTP_GET, .handler = camera_mjpg_get},
		{.uri = "/events.json", .method = HTTP_GET, .handler = events_get},
		{.uri = "/update", .method = HTTP_POST, .handler = update_post},
		{.uri = "/scroll", .method = HTTP_POST, .handler = scroll_post},
		{.uri = "/rotate", .method = HTTP_POST, .handler = rotate_post},
		{.uri = "/view", .method = HTTP_POST, .handler = view_post},
		{.uri = "/talk/connect", .method = HTTP_POST, .handler = talk_post},
		{.uri = "/refresh", .method = HTTP_POST, .handler = refresh_post},
		{.uri = "/ota", .method = HTTP_POST, .handler = ota_post},
		{.uri = "/sd/format", .method = HTTP_POST, .handler = sd_format_post},
		{.uri = "/sd*", .method = HTTP_GET, .handler = sd_get},
	};
	for (size_t i = 0; i < sizeof uris / sizeof uris[0]; i++) {
		httpd_register_uri_handler(server, &uris[i]);
	}
	ESP_LOGI(TAG, "web server on port 80 (/, /log, /screenshot, /camera, /scroll, /rotate, /view, /ota, /sd)");
	return ESP_OK;
}
