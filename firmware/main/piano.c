#include "piano.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#include "battery.h"
#include "bsp/m5stack_tab5.h"
#include "cJSON.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "sdcard.h"
#include "tutor.h"
#include "usb/usb_host.h"
#include "usb_midi_host.h"

static const char *TAG = "piano";

#define DIR           BSP_SD_MOUNT_POINT "/piano"
#define LIST_PATH     DIR "/sessions.jsonl"
#define MAX_EVENTS    65536 /* 512 KB in PSRAM, hours of playing */
#define MAX_SESSIONS  512   /* kept in memory for the totals */
#define CHECKPOINT_US (60LL * 1000000)
/* Keyboards send their accompaniment on channels 9-16: recorded, but not shown as keys or counted */
#define PLAYED_CHANNELS 8

typedef struct {
	uint32_t ms; /* since the first note */
	uint8_t len;
	uint8_t b[3];
} ev_t;

/* Shared with the USB task (on_midi) and the screen: only under s_mux */
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static ev_t *s_ev, *s_spare; /* swapped when a session ends, so notes played meanwhile start the next one */
static int s_count;
static uint32_t s_notes;
static int64_t s_start_us, s_last_note_us;
static uint32_t s_keys[4];

static TaskHandle_t s_task;
static volatile bool s_want_open;
static volatile bool s_powered, s_usb_failed, s_save_failed;

static SemaphoreHandle_t s_list_lock;
static piano_session_t *s_list; /* oldest first */
static int s_list_n;
static bool s_list_loaded;
static char s_file[48]; /* name of the running session's file, set by its first save */

/* ---------- from the keyboard (USB task: must not block) ---------- */

static void on_midi(const uint8_t *msg, size_t len, void *arg)
{
	if (!s_want_open || len < 2 || msg[0] < 0x80 || msg[0] >= 0xF0) {
		return; /* closed; clock, active sensing, SysEx */
	}
	uint8_t type = msg[0] & 0xF0;
	bool note_msg = (type == 0x90 || type == 0x80) && len == 3;
	bool down = note_msg && type == 0x90 && msg[2] > 0;
	bool played = note_msg && (msg[0] & 0x0F) < PLAYED_CHANNELS;
	int64_t now = esp_timer_get_time();
	bool pressed = false;

	portENTER_CRITICAL(&s_mux);
	if (played) {
		uint32_t bit = 1u << (msg[1] & 31), *w = &s_keys[(msg[1] & 127) >> 5];
		if (!down) {
			*w &= ~bit;
		} else if (!(*w & bit)) { /* layered voices send the same key on two channels: count it once */
			*w |= bit;
			pressed = true;
			if (s_count == 0) {
				s_start_us = now;
				s_notes = 0;
			}
			s_notes++;
			s_last_note_us = now;
		}
	}
	if ((s_count > 0 || pressed) && s_count < MAX_EVENTS) {
		ev_t *e = &s_ev[s_count++];
		e->ms = (uint32_t)((now - s_start_us) / 1000);
		e->len = (uint8_t)len;
		memset(e->b, 0, sizeof e->b);
		memcpy(e->b, msg, len);
	}
	portEXIT_CRITICAL(&s_mux);
	if (pressed || (played && !down)) {
		tutor_key(msg[1] & 127, pressed);
	}
}

/* ---------- MIDI file ---------- */

static uint8_t *put_varlen(uint8_t *p, uint32_t v)
{
	for (int shift = 21; shift > 0; shift -= 7) {
		if (v >> shift) {
			*p++ = 0x80 | ((v >> shift) & 0x7F);
		}
	}
	*p++ = v & 0x7F;
	return p;
}

/* Format 0, 500 ticks per beat at 120 BPM: one tick is one millisecond */
static bool write_midi(const char *path, const ev_t *ev, int n)
{
	static const uint8_t head[] = {'M', 'T', 'h', 'd', 0, 0, 0, 6, 0, 0, 0, 1, 500 >> 8, 500 & 0xFF,
	                               'M', 'T', 'r', 'k', 0, 0, 0, 0, /* length, filled in below */
	                               0, 0xFF, 0x51, 3, 0x07, 0xA1, 0x20};
	/* an event takes at most 7 bytes, and every note still held at the end one more event */
	uint8_t *buf = heap_caps_malloc(sizeof head + (size_t)n * 14 + 16, MALLOC_CAP_SPIRAM);
	uint32_t(*held)[4] = calloc(16, sizeof *held);
	if (!buf || !held) {
		free(buf);
		free(held);
		return false;
	}
	memcpy(buf, head, sizeof head);
	uint8_t *p = buf + sizeof head;
	uint32_t at = 0;
	for (int i = 0; i < n; i++) {
		const ev_t *e = &ev[i];
		p = put_varlen(p, e->ms - at);
		at = e->ms;
		memcpy(p, e->b, e->len);
		p += e->len;
		uint8_t type = e->b[0] & 0xF0, ch = e->b[0] & 0x0F, note = e->b[1] & 127;
		if (type == 0x90 && e->b[2] > 0) {
			held[ch][note >> 5] |= 1u << (note & 31);
		} else if (type == 0x80 || type == 0x90) {
			held[ch][note >> 5] &= ~(1u << (note & 31));
		}
	}
	for (int ch = 0; ch < 16; ch++) {
		for (int note = 0; note < 128; note++) {
			if (held[ch][note >> 5] & (1u << (note & 31))) {
				*p++ = 0;
				*p++ = 0x80 | ch;
				*p++ = note;
				*p++ = 0;
			}
		}
	}
	free(held);
	static const uint8_t end[] = {0, 0xFF, 0x2F, 0};
	memcpy(p, end, sizeof end);
	p += sizeof end;
	uint32_t track = (uint32_t)(p - buf - 22);
	for (int i = 0; i < 4; i++) {
		buf[18 + i] = track >> (24 - 8 * i);
	}

	/* Write next to the old copy and swap, so a power cut never leaves a half-written recording */
	char tmp[96];
	snprintf(tmp, sizeof tmp, "%s.new", path);
	FILE *f = fopen(tmp, "wb");
	bool ok = f && fwrite(buf, 1, p - buf, f) == (size_t)(p - buf);
	if (f) {
		ok &= fclose(f) == 0;
	}
	free(buf);
	if (ok) {
		remove(path);
		ok = rename(tmp, path) == 0;
	}
	return ok;
}

/* ---------- sessions ---------- */

static void list_add(const piano_session_t *s)
{
	xSemaphoreTake(s_list_lock, portMAX_DELAY);
	if (s_list_n == MAX_SESSIONS) {
		memmove(&s_list[0], &s_list[1], (MAX_SESSIONS - 1) * sizeof *s_list);
		s_list_n--;
	}
	s_list[s_list_n++] = *s;
	xSemaphoreGive(s_list_lock);
}

static void list_load(void)
{
	s_list_loaded = true;
	mkdir(DIR, 0775);
	FILE *f = fopen(LIST_PATH, "r");
	if (!f) {
		return;
	}
	char line[200];
	while (fgets(line, sizeof line, f)) {
		cJSON *j = cJSON_Parse(line);
		const cJSON *start = cJSON_GetObjectItem(j, "start"), *secs = cJSON_GetObjectItem(j, "seconds"),
		            *notes = cJSON_GetObjectItem(j, "notes");
		if (cJSON_IsNumber(start) && cJSON_IsNumber(secs) && cJSON_IsNumber(notes)) {
			piano_session_t s = {(int64_t)start->valuedouble, (uint32_t)secs->valuedouble, (uint32_t)notes->valuedouble};
			list_add(&s);
		}
		cJSON_Delete(j);
	}
	fclose(f);
	ESP_LOGI(TAG, "%d earlier sessions", s_list_n);
}

static int64_t wall_time(int64_t at_us)
{
	int64_t now = (int64_t)time(NULL);
	return now > 1700000000 ? now - (esp_timer_get_time() - at_us) / 1000000 : 0;
}

static bool save(const ev_t *ev, int n, int64_t start_us)
{
	if (!sdcard_mounted()) {
		return false;
	}
	if (!s_file[0]) {
		time_t t = (time_t)wall_time(start_us);
		struct tm tm;
		if (t) {
			localtime_r(&t, &tm);
			strftime(s_file, sizeof s_file, "%Y-%m-%d_%H-%M-%S.mid", &tm);
		} else {
			snprintf(s_file, sizeof s_file, "no-clock-%08lx.mid", (unsigned long)esp_random());
		}
	}
	char path[80];
	snprintf(path, sizeof path, DIR "/%s", s_file);
	bool ok = write_midi(path, ev, n);
	if (!ok) {
		ESP_LOGW(TAG, "could not save %s", path);
	}
	return ok;
}

static void finish_session(void)
{
	portENTER_CRITICAL(&s_mux);
	ev_t *ev = s_ev;
	int n = s_count;
	uint32_t notes = s_notes;
	int64_t start = s_start_us, last = s_last_note_us;
	s_ev = s_spare;
	s_spare = ev;
	s_count = 0;
	s_notes = 0;
	portEXIT_CRITICAL(&s_mux);

	if (n > 0 && notes >= PIANO_MIN_NOTES) {
		piano_session_t s = {wall_time(start), (uint32_t)((last - start) / 1000000), notes};
		s_save_failed = !save(ev, n, start);
		list_add(&s);
		FILE *f = s_save_failed ? NULL : fopen(LIST_PATH, "a");
		if (f) {
			fprintf(f, "{\"start\":%lld,\"seconds\":%lu,\"notes\":%lu,\"file\":\"%s\"}\n", (long long)s.start,
			        (unsigned long)s.seconds, (unsigned long)s.notes, s_file);
			s_save_failed = fclose(f) != 0;
		} else {
			s_save_failed = true;
		}
		ESP_LOGI(TAG, "session of %lu s, %lu notes: %s", (unsigned long)s.seconds, (unsigned long)s.notes,
		         s_save_failed ? "NOT saved" : s_file);
	}
	s_file[0] = 0;
}

/* ---------- USB port ---------- */

static void usb_lib_task(void *arg)
{
	while (true) {
		uint32_t flags;
		usb_host_lib_handle_events(portMAX_DELAY, &flags);
		if (flags & USB_HOST_LIB_EVENT_FLAGS_NO_CLIENTS) {
			usb_host_device_free_all();
		}
	}
}

/* Not bsp_usb_host_start(): it switches the 5 V through the esp_io_expander driver, whose start resets the
 * chip that also powers the Wi-Fi chip (see battery.c). Stays installed once started. */
static bool usb_start(void)
{
	static bool installed, running;
	if (running) {
		return true;
	}
	esp_err_t err = ESP_OK;
	if (!installed) {
		const usb_host_config_t cfg = {.intr_flags = ESP_INTR_FLAG_LOWMED};
		err = usb_host_install(&cfg);
		if (err == ESP_OK) {
			installed = true;
			if (xTaskCreatePinnedToCoreWithCaps(usb_lib_task, "usb_lib", 4096, NULL, 10, NULL, tskNO_AFFINITY,
			                                    MALLOC_CAP_SPIRAM) != pdPASS) {
				err = ESP_ERR_NO_MEM;
			}
		}
	}
	if (err == ESP_OK) {
		err = usb_midi_host_start(on_midi, NULL);
	}
	running = err == ESP_OK;
	if (!running) {
		ESP_LOGE(TAG, "USB host did not start: %s", esp_err_to_name(err));
	}
	return running;
}

static void piano_task(void *arg)
{
	bool was_connected = false;
	int64_t saved_at = 0;
	int saved_count = 0;
	while (true) {
		ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(s_powered || s_want_open ? 200 : 5000));
		if (!s_list_loaded && sdcard_mounted()) {
			list_load();
		}
		if (s_want_open && !s_powered) {
			s_usb_failed = !usb_start() || battery_usb_power(true) != ESP_OK;
			s_powered = true;
			ESP_LOGI(TAG, "USB-A port on (internal memory free %u, largest block %u)",
			         (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA),
			         (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA));
		} else if (!s_want_open && s_powered) {
			tutor_release_keyboard();
			battery_usb_power(false);
			s_powered = false;
			portENTER_CRITICAL(&s_mux);
			memset(s_keys, 0, sizeof s_keys);
			portEXIT_CRITICAL(&s_mux);
			ESP_LOGI(TAG, "USB-A port off");
		}

		bool connected = usb_midi_host_connected();
		if (connected != was_connected) {
			ESP_LOGI(TAG, "keyboard %s", connected ? "connected" : "disconnected");
			was_connected = connected;
			tutor_keyboard(connected);
			portENTER_CRITICAL(&s_mux);
			memset(s_keys, 0, sizeof s_keys); /* keys held while unplugged never send their release */
			portEXIT_CRITICAL(&s_mux);
		}

		int64_t now = esp_timer_get_time();
		portENTER_CRITICAL(&s_mux);
		int n = s_count;
		uint32_t notes = s_notes;
		int64_t idle = now - s_last_note_us, start = s_start_us;
		portEXIT_CRITICAL(&s_mux);
		if (n == 0) {
			saved_at = now;
			saved_count = 0;
		} else if (!s_powered || idle > PIANO_IDLE_S * 1000000LL || n >= MAX_EVENTS) {
			finish_session();
			saved_at = now;
			saved_count = 0;
		} else if (now - saved_at > CHECKPOINT_US && n != saved_count && notes >= PIANO_MIN_NOTES) {
			/* once a minute, so a flat battery costs at most a minute of playing */
			s_save_failed = !save(s_ev, n, start);
			saved_at = now;
			saved_count = n;
		}
	}
}

/* ---------- for the screen ---------- */

void piano_open(void)
{
	s_want_open = true;
	if (!s_task) {
		tutor_init();
		s_list_lock = xSemaphoreCreateMutex();
		s_list = heap_caps_calloc(MAX_SESSIONS, sizeof *s_list, MALLOC_CAP_SPIRAM);
		s_ev = heap_caps_malloc(MAX_EVENTS * sizeof *s_ev, MALLOC_CAP_SPIRAM);
		s_spare = heap_caps_malloc(MAX_EVENTS * sizeof *s_spare, MALLOC_CAP_SPIRAM);
		/* PSRAM stack: internal memory is scarce. Such a task must not write to flash (NVS). */
		if (!s_list_lock || !s_list || !s_ev || !s_spare ||
		    xTaskCreatePinnedToCoreWithCaps(piano_task, "piano", 8192, NULL, 4, &s_task, tskNO_AFFINITY,
		                                    MALLOC_CAP_SPIRAM) != pdPASS) {
			ESP_LOGE(TAG, "no memory");
			s_usb_failed = true;
			s_task = NULL;
			return;
		}
	}
	xTaskNotifyGive(s_task);
}

void piano_close(void)
{
	s_want_open = false;
	if (s_task) {
		xTaskNotifyGive(s_task);
	}
}

piano_info_t piano_info(void)
{
	piano_info_t i = {
		.open = s_powered,
		.usb_failed = s_usb_failed,
		.connected = usb_midi_host_connected(),
		.can_light = usb_midi_host_can_send(),
		.save_failed = s_save_failed,
	};
	portENTER_CRITICAL(&s_mux);
	i.recording = s_count > 0;
	i.notes = s_notes;
	i.seconds = s_count > 0 ? (uint32_t)((s_last_note_us - s_start_us) / 1000000) : 0;
	memcpy(i.keys, s_keys, sizeof i.keys);
	portEXIT_CRITICAL(&s_mux);
	return i;
}

int piano_recent(piano_session_t *out, int max)
{
	if (!s_task) {
		return 0;
	}
	xSemaphoreTake(s_list_lock, portMAX_DELAY);
	int n = s_list_n < max ? s_list_n : max;
	for (int i = 0; i < n; i++) {
		out[i] = s_list[s_list_n - 1 - i];
	}
	xSemaphoreGive(s_list_lock);
	return n;
}

void piano_totals(uint32_t *today, uint32_t *week)
{
	*today = *week = 0;
	time_t now = time(NULL);
	if (!s_task || now < 1700000000) {
		return;
	}
	struct tm tm;
	localtime_r(&now, &tm);
	tm.tm_hour = tm.tm_min = tm.tm_sec = 0;
	tm.tm_isdst = -1;
	time_t day = mktime(&tm);
	tm.tm_mday -= 6;
	tm.tm_isdst = -1;
	time_t first = mktime(&tm);
	xSemaphoreTake(s_list_lock, portMAX_DELAY);
	for (int i = 0; i < s_list_n; i++) {
		*today += s_list[i].start >= day ? s_list[i].seconds : 0;
		*week += s_list[i].start >= first ? s_list[i].seconds : 0;
	}
	xSemaphoreGive(s_list_lock);
}
