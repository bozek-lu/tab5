#include "camera.h"

#include <fcntl.h>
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

static const char *TAG = "camera";

#define NBUF 2

static SemaphoreHandle_t s_lock;
static bool s_inited;
static int s_fd = -1;
static int s_users;
static uint8_t *s_buf[NBUF];
static size_t s_buf_len;
static uint32_t s_w, s_h, s_fmt;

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
	s_w = fmt.fmt.pix.width;
	s_h = fmt.fmt.pix.height;
	s_fmt = fmt.fmt.pix.pixelformat;
	ESP_LOGI(TAG, "streaming %lux%lu, format %.4s", (unsigned long)s_w, (unsigned long)s_h, (const char *)&s_fmt);
	return ESP_OK;
}

esp_err_t camera_acquire(void)
{
	lock();
	esp_err_t err = ESP_OK;
	if (s_fd < 0) {
		err = open_stream();
	}
	if (err == ESP_OK) {
		s_users++;
	}
	unlock();
	return err;
}

void camera_release(void)
{
	lock();
	if (s_users > 0 && --s_users == 0 && s_fd >= 0) {
		int type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
		ioctl(s_fd, VIDIOC_STREAMOFF, &type);
		close(s_fd);
		s_fd = -1;
		ESP_LOGI(TAG, "stopped");
	}
	unlock();
}

bool camera_live(void)
{
	return s_users > 0;
}

esp_err_t camera_jpeg(uint8_t *out, size_t cap, uint32_t *size, int quality)
{
	lock();
	if (s_fd < 0) {
		unlock();
		return ESP_ERR_INVALID_STATE;
	}
	struct v4l2_buffer b = {.type = V4L2_BUF_TYPE_VIDEO_CAPTURE, .memory = V4L2_MEMORY_MMAP};
	esp_err_t err = ioctl(s_fd, VIDIOC_DQBUF, &b) == 0 ? ESP_OK : ESP_FAIL;
	if (err == ESP_OK) {
		jpeg_encode_cfg_t cfg = {
			.width = s_w,
			.height = s_h,
			.src_type = s_fmt == V4L2_PIX_FMT_RGB24 ? JPEG_ENCODE_IN_FORMAT_RGB888 : JPEG_ENCODE_IN_FORMAT_RGB565,
			.sub_sample = JPEG_DOWN_SAMPLING_YUV420,
			.image_quality = quality,
		};
		err = jpegenc_encode(&cfg, s_buf[b.index], b.bytesused ? b.bytesused : s_buf_len, out, cap, size);
		ioctl(s_fd, VIDIOC_QBUF, &b);
	}
	unlock();
	return err;
}
