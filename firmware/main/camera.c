#include "camera.h"

#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

#include "bsp/m5stack_tab5.h"
#include "esp_log.h"
#include "esp_video_device.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "jpegenc.h"
#include "linux/videodev2.h"
#include "nvs.h"
#include "events.h"
#include "power.h"
#include "esp_timer.h"
#include "config.h"
#include "driver/ppa.h"
#include "esp_heap_caps.h"
#include "esp_video_isp_ioctl.h"
#include <math.h>

static const char *TAG = "camera";

#define NBUF 2

static SemaphoreHandle_t s_lock;
static bool s_inited;
static int s_fd = -1;
static int s_users;
static uint8_t *s_buf[NBUF];
static size_t s_buf_len;
static uint32_t s_w, s_h, s_fmt;

/*
 * White balance. Espressif's automatic one (in the IPA) left whites magenta-blue on this sensor, and
 * this chip revision has no white-balance block: the ISP multiplies red/blue gains into the colour
 * matrix. So the firmware measures each frame itself (gray world over near-neutral pixels) and sets
 * those gains on the ISP device. The gains are kept between sessions, so a new view starts balanced.
 */
static int s_isp_fd = -1;
static float s_rgain = 1.0f, s_bgain = 1.0f;

static void awb_set(uint32_t id, float gain)
{
	struct v4l2_ext_control c = {.id = id, .value = (int32_t)(gain * V4L2_CID_RED_BALANCE_DEN)};
	struct v4l2_ext_controls cs = {.ctrl_class = V4L2_CTRL_CLASS_USER, .count = 1, .controls = &c};
	ioctl(s_isp_fd, VIDIOC_S_EXT_CTRLS, &cs);
}

static void awb_apply(void)
{
	if (s_isp_fd >= 0) {
		awb_set(V4L2_CID_RED_BALANCE, s_rgain);
		awb_set(V4L2_CID_BLUE_BALANCE, s_bgain);
	}
}

static float clampf(float v, float lo, float hi)
{
	return v < lo ? lo : v > hi ? hi : v;
}

/* One step towards equal R, G and B averages of near-neutral pixels (every 8th pixel each way) */
static void awb_update(const uint16_t *px, uint32_t w, uint32_t h)
{
	if (s_isp_fd < 0 || s_fmt != V4L2_PIX_FMT_RGB565) {
		return;
	}
	uint64_t nr = 0, ng = 0, nb = 0, ar = 0, ag = 0, ab = 0;
	uint32_t n = 0, an = 0;
	for (uint32_t y = 4; y < h; y += 8) {
		const uint16_t *row = px + (size_t)y * w;
		for (uint32_t x = 4; x < w; x += 8) {
			uint16_t v = row[x];
			int r = ((v >> 11) & 31) << 3, g = ((v >> 5) & 63) << 2, b = (v & 31) << 3;
			int mx = r > g ? (r > b ? r : b) : (g > b ? g : b);
			int mn = r < g ? (r < b ? r : b) : (g < b ? g : b);
			if (mx > 245 || g < 24) {
				continue; /* clipped or too dark to say anything */
			}
			ar += r, ag += g, ab += b, an++;
			if ((mx - mn) * 10 < mx * 3) { /* within 30%: probably something grey or white */
				nr += r, ng += g, nb += b, n++;
			}
		}
	}
	if (n < 300) { /* hardly anything neutral in view: fall back to the whole picture */
		nr = ar, ng = ag, nb = ab, n = an;
	}
	if (n < 300 || nr == 0 || nb == 0) {
		return;
	}
	/* Aim a little warm (R 3% over G, B 5% under): exactly neutral looks cold under room light */
	float r_err = 1.03f * ng / nr, b_err = 0.95f * ng / nb;
	float rg = clampf(s_rgain * powf(r_err, 0.6f), 0.25f, 3.9f);
	float bg = clampf(s_bgain * powf(b_err, 0.6f), 0.25f, 3.9f);
	if (fabsf(rg - s_rgain) > 0.004f || fabsf(bg - s_bgain) > 0.004f) {
		s_rgain = rg;
		s_bgain = bg;
		awb_apply();
	}
}

static void lock(void)
{
	static portMUX_TYPE m = portMUX_INITIALIZER_UNLOCKED;
	if (!s_lock) {
		SemaphoreHandle_t l = xSemaphoreCreateMutex();
		portENTER_CRITICAL(&m);
		if (!s_lock) {
			s_lock = l;
			l = NULL;
		}
		portEXIT_CRITICAL(&m);
		if (l) {
			vSemaphoreDelete(l);
		}
	}
	xSemaphoreTake(s_lock, portMAX_DELAY);
}

static void unlock(void)
{
	xSemaphoreGive(s_lock);
}

static esp_err_t open_stream(void)
{
	if (!s_inited) {
		esp_err_t err = bsp_camera_start(NULL);
		if (err != ESP_OK) {
			ESP_LOGE(TAG, "camera start failed: %s", esp_err_to_name(err));
			return err;
		}
		s_inited = true;
	}
	int fd = open(ESP_VIDEO_MIPI_CSI_DEVICE_NAME, O_RDWR);
	if (fd < 0) {
		ESP_LOGE(TAG, "cannot open %s", ESP_VIDEO_MIPI_CSI_DEVICE_NAME);
		return ESP_ERR_NOT_FOUND;
	}
	/* The sensor sits upside down for a Tab5 in landscape: flip both ways (= turn 180°) */
	struct v4l2_ext_control flip[2] = {{.id = V4L2_CID_VFLIP, .value = 1}, {.id = V4L2_CID_HFLIP, .value = 1}};
	struct v4l2_ext_controls ctrls = {.ctrl_class = V4L2_CTRL_CLASS_USER, .count = 2, .controls = flip};
	if (ioctl(fd, VIDIOC_S_EXT_CTRLS, &ctrls) != 0) {
		ESP_LOGW(TAG, "could not flip the picture");
	}
	struct v4l2_format fmt = {.type = V4L2_BUF_TYPE_VIDEO_CAPTURE};
	struct v4l2_requestbuffers req = {.count = NBUF, .type = V4L2_BUF_TYPE_VIDEO_CAPTURE, .memory = V4L2_MEMORY_MMAP};
	if (ioctl(fd, VIDIOC_G_FMT, &fmt) != 0 || ioctl(fd, VIDIOC_REQBUFS, &req) != 0) {
		ESP_LOGE(TAG, "format/buffers failed");
		close(fd);
		return ESP_FAIL;
	}
	for (int i = 0; i < NBUF; i++) {
		struct v4l2_buffer b = {.type = V4L2_BUF_TYPE_VIDEO_CAPTURE, .memory = V4L2_MEMORY_MMAP, .index = i};
		if (ioctl(fd, VIDIOC_QUERYBUF, &b) != 0) {
			close(fd);
			return ESP_FAIL;
		}
		s_buf[i] = mmap(NULL, b.length, PROT_READ | PROT_WRITE, MAP_SHARED, fd, b.m.offset);
		s_buf_len = b.length;
		if (s_buf[i] == MAP_FAILED || ioctl(fd, VIDIOC_QBUF, &b) != 0) {
			close(fd);
			return ESP_FAIL;
		}
	}
	int type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
	if (ioctl(fd, VIDIOC_STREAMON, &type) != 0) {
		close(fd);
		return ESP_FAIL;
	}
	s_fd = fd;
	s_isp_fd = open(ESP_VIDEO_ISP1_DEVICE_NAME, O_RDWR);
	if (s_isp_fd < 0) {
		ESP_LOGW(TAG, "no ISP device: white balance stays as it is");
	}
	awb_apply();
	s_w = fmt.fmt.pix.width;
	s_h = fmt.fmt.pix.height;
	s_fmt = fmt.fmt.pix.pixelformat;
	ESP_LOGI(TAG, "streaming %lux%lu, format %.4s", (unsigned long)s_w, (unsigned long)s_h, (const char *)&s_fmt);
	return ESP_OK;
}

static volatile int s_blocked = -1; /* -1: not read from NVS yet */
static char s_viewer[64];
static int64_t s_on_since;

bool camera_blocked(void)
{
	if (s_blocked < 0) {
		uint8_t v = 0;
		nvs_handle_t h;
		if (nvs_open("camera", NVS_READONLY, &h) == ESP_OK) {
			nvs_get_u8(h, "blocked", &v);
			nvs_close(h);
		}
		s_blocked = v;
	}
	return s_blocked > 0;
}

void camera_set_blocked(bool blocked)
{
	s_blocked = blocked;
	nvs_handle_t h;
	if (nvs_open("camera", NVS_READWRITE, &h) == ESP_OK) {
		nvs_set_u8(h, "blocked", blocked);
		nvs_commit(h);
		nvs_close(h);
	}
	ESP_LOGW(TAG, "camera %s on the device", blocked ? "locked" : "unlocked");
	events_add(blocked ? "camera_locked" : "camera_unlocked", "Camera %s on the Tab5", blocked ? "locked" : "unlocked");
}

/* Own small lock: the frame lock can be held for a whole frame, and the UI reads this every tick */
static portMUX_TYPE s_viewer_mux = portMUX_INITIALIZER_UNLOCKED;

void camera_set_viewer(const char *who)
{
	char tmp[sizeof s_viewer];
	snprintf(tmp, sizeof tmp, "%s", who ? who : "");
	portENTER_CRITICAL(&s_viewer_mux);
	memcpy(s_viewer, tmp, sizeof s_viewer);
	portEXIT_CRITICAL(&s_viewer_mux);
}

void camera_viewer(char *out, size_t size)
{
	char tmp[sizeof s_viewer];
	portENTER_CRITICAL(&s_viewer_mux);
	memcpy(tmp, s_viewer, sizeof tmp);
	portEXIT_CRITICAL(&s_viewer_mux);
	snprintf(out, size, "%s", tmp);
}

esp_err_t camera_acquire(void)
{
	if (camera_blocked()) {
		return ESP_ERR_NOT_ALLOWED;
	}
	lock();
	esp_err_t err = ESP_OK;
	if (s_fd < 0) {
		err = open_stream();
	}
	bool first = false;
	if (err == ESP_OK) {
		first = s_users++ == 0;
	}
	unlock();
	if (first) {
		char who[64];
		camera_viewer(who, sizeof who);
		s_on_since = esp_timer_get_time();
		events_add("camera_on", "Camera on: %s", who[0] ? who : "someone");
		power_camera(true);
	}
	return err;
}

void camera_release(void)
{
	bool last = false;
	lock();
	if (s_users > 0 && --s_users == 0 && s_fd >= 0) {
		int type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
		ioctl(s_fd, VIDIOC_STREAMOFF, &type);
		close(s_fd);
		s_fd = -1;
		if (s_isp_fd >= 0) {
			close(s_isp_fd);
			s_isp_fd = -1;
		}
		ESP_LOGI(TAG, "stopped (white balance r %.2f b %.2f)", s_rgain, s_bgain);
		last = true;
	}
	unlock();
	if (last) {
		char who[64];
		camera_viewer(who, sizeof who);
		events_add("camera_off", "Camera off after %lld s (%s)", (esp_timer_get_time() - s_on_since) / 1000000,
		           who[0] ? who : "someone");
		power_camera(false);
	}
}

bool camera_live(void)
{
	return s_users > 0;
}

/* Turning a frame (PPA, the P4's 2D engine) into a buffer of its own */
static ppa_client_handle_t s_ppa;
static uint8_t *s_rot_buf;
static size_t s_rot_size;

static const uint8_t *turn_frame(const uint8_t *in, int ccw, uint32_t *w, uint32_t *h)
{
	if (ccw == 0 || s_fmt != V4L2_PIX_FMT_RGB565) {
		return in;
	}
	if (!s_ppa) {
		ppa_client_config_t c = {.oper_type = PPA_OPERATION_SRM, .max_pending_trans_num = 1};
		if (ppa_register_client(&c, &s_ppa) != ESP_OK) {
			return in;
		}
	}
	size_t need = ((size_t)s_w * s_h * 2 + 127) & ~(size_t)127;
	if (s_rot_size < need) {
		heap_caps_free(s_rot_buf);
		s_rot_buf = heap_caps_aligned_calloc(128, 1, need, MALLOC_CAP_SPIRAM | MALLOC_CAP_DMA);
		s_rot_size = s_rot_buf ? need : 0;
		if (!s_rot_buf) {
			return in;
		}
	}
	bool swap = ccw == 90 || ccw == 270;
	uint32_t ow = swap ? s_h : s_w, oh = swap ? s_w : s_h;
	ppa_srm_oper_config_t op = {
		.in = {.buffer = in, .pic_w = s_w, .pic_h = s_h, .block_w = s_w, .block_h = s_h,
		       .srm_cm = PPA_SRM_COLOR_MODE_RGB565},
		.out = {.buffer = s_rot_buf, .buffer_size = s_rot_size, .pic_w = ow, .pic_h = oh,
		        .srm_cm = PPA_SRM_COLOR_MODE_RGB565},
		.rotation_angle = ccw == 90    ? PPA_SRM_ROTATION_ANGLE_90
		                  : ccw == 180 ? PPA_SRM_ROTATION_ANGLE_180
		                               : PPA_SRM_ROTATION_ANGLE_270,
		.scale_x = 1.0f,
		.scale_y = 1.0f,
		.mode = PPA_TRANS_MODE_BLOCKING,
	};
	if (ppa_do_scale_rotate_mirror(s_ppa, &op) != ESP_OK) {
		return in;
	}
	*w = ow;
	*h = oh;
	return s_rot_buf;
}

esp_err_t camera_jpeg(uint8_t *out, size_t cap, uint32_t *size, int quality, int screen_rot)
{
	lock();
	if (s_fd < 0) {
		unlock();
		return ESP_ERR_INVALID_STATE;
	}
	struct v4l2_buffer b = {.type = V4L2_BUF_TYPE_VIDEO_CAPTURE, .memory = V4L2_MEMORY_MMAP};
	esp_err_t err = ioctl(s_fd, VIDIOC_DQBUF, &b) == 0 ? ESP_OK : ESP_FAIL;
	if (err == ESP_OK) {
		awb_update((const uint16_t *)s_buf[b.index], s_w, s_h);
		int ccw = ((screen_rot - CAMERA_UPRIGHT_ROT) % 360 + 360) % 360;
		uint32_t w = s_w, h = s_h;
		/* turning uses the same 2D DMA as the screen: one at a time (see jpegenc.c) */
		const uint8_t *src = s_buf[b.index];
		if (bsp_display_lock(2000)) {
			src = turn_frame(s_buf[b.index], ccw, &w, &h);
			bsp_display_unlock();
		}
		jpeg_encode_cfg_t cfg = {
			.width = w,
			.height = h,
			.src_type = s_fmt == V4L2_PIX_FMT_RGB24 ? JPEG_ENCODE_IN_FORMAT_RGB888 : JPEG_ENCODE_IN_FORMAT_RGB565,
			.sub_sample = JPEG_DOWN_SAMPLING_YUV420,
			.image_quality = quality,
		};
		size_t in_size = src == s_buf[b.index] ? (b.bytesused ? b.bytesused : s_buf_len) : (size_t)w * h * 2;
		err = jpegenc_encode(&cfg, src, in_size, out, cap, size);
		ioctl(s_fd, VIDIOC_QBUF, &b);
	}
	unlock();
	return err;
}
