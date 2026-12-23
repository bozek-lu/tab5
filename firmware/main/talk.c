#include "talk.h"

#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <netdb.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "bsp/m5stack_tab5.h"
#include "cJSON.h"
#include "config.h"
#include "creds.h"
#include "esp_codec_dev.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "events.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/stream_buffer.h"
#include "freertos/task.h"
#include "lwip/sockets.h"
#include "nvs.h"
#include "power.h"
#include "wifi.h"

static const char *TAG = "talk";

/* 16 kHz mono 16-bit on the network; the codecs run in stereo (esp_codec_dev takes even channel counts) */
#define RATE        16000
#define FRAME       320                 /* samples in 20 ms */
#define FRAME_BYTES (FRAME * 2)
#define STREAM_SIZE (RATE * 2 * 3)      /* 3 s each way */
#define PREBUFFER   (FRAME_BYTES * 8)   /* 160 ms before playing starts, evens out Wi-Fi */
#define MIC_GAIN_DB 30.0f
#define MAX_TALK_S  120
#define MAX_PAYLOAD 4096
#define LINK_SILENT_S 75                /* homepi pings every 25 s */
#define FULL_WIFI_S 10                  /* stay off power save this long after the last word */

static TaskHandle_t s_net, s_audio;
static StreamBufferHandle_t s_rx, s_tx; /* to the speaker, from the microphones */
static volatile bool s_wake, s_pressed, s_recording, s_incoming, s_beep, s_chime, s_settings_changed;
static volatile int64_t s_active_at, s_note_at;
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static talk_info_t s_info = {.volume = 70};

/* ---------- state for the UI ---------- */

static void note(const char *text)
{
	portENTER_CRITICAL(&s_mux);
	strlcpy(s_info.note, text, sizeof s_info.note);
	portEXIT_CRITICAL(&s_mux);
	s_note_at = esp_timer_get_time();
}

talk_info_t talk_info(void)
{
	portENTER_CRITICAL(&s_mux);
	talk_info_t t = s_info;
	portEXIT_CRITICAL(&s_mux);
	int64_t now = esp_timer_get_time();
	if (now - s_note_at > 6 * 1000000) {
		t.note[0] = 0;
	}
	t.incoming = s_incoming;
	t.mic = s_recording;
	t.idle_s = (int)((now - s_active_at) / 1000000);
	return t;
}

static void save_setting(const char *key, uint8_t value)
{
	nvs_handle_t h;
	if (nvs_open("talk", NVS_READWRITE, &h) == ESP_OK) {
		nvs_set_u8(h, key, value);
		nvs_commit(h);
		nvs_close(h);
	}
}

static void poke(void)
{
	if (s_net) {
		xTaskNotifyGive(s_net);
	}
	if (s_audio) {
		xTaskNotifyGive(s_audio);
	}
}

void talk_set_volume(int volume)
{
	volume = volume < 10 ? 10 : volume > 100 ? 100 : volume;
	s_info.volume = volume;
	save_setting("vol", volume);
	s_beep = true;
	s_settings_changed = true;
	poke();
}

void talk_set_off(bool off)
{
	s_info.off = off;
	save_setting("off", off);
	s_settings_changed = true;
	ESP_LOGI(TAG, "do not disturb %s", off ? "on" : "off");
	poke();
}

void talk_set_quiet(bool quiet)
{
	s_info.quiet = quiet;
	if (quiet) {
		s_incoming = false; /* play() throws away what is still buffered */
	}
	s_settings_changed = true;
	ESP_LOGI(TAG, "quiet %s", quiet ? "on (face down)" : "off");
	poke();
}

static bool silent(void)
{
	return s_info.off || s_info.quiet;
}

void talk_chime(void)
{
	if (!silent()) {
		s_chime = true;
		poke();
	}
}

void talk_wake(void)
{
	s_wake = true;
	poke();
}

bool talk_press(bool down)
{
	if (down) {
		if (s_incoming || !s_net || !s_audio) {
			return false;
		}
		s_active_at = esp_timer_get_time();
		portENTER_CRITICAL(&s_mux);
		s_info.note[0] = 0;
		portEXIT_CRITICAL(&s_mux);
	}
	s_pressed = down;
	poke();
	return true;
}

/* ---------- audio ---------- */

static esp_codec_dev_handle_t s_spk, s_mic;

static bool open_codec(esp_codec_dev_handle_t dev)
{
	esp_codec_dev_sample_info_t fs = {.bits_per_sample = 16, .channel = 2, .sample_rate = RATE};
	return dev && esp_codec_dev_open(dev, &fs) == ESP_CODEC_DEV_OK;
}

static void write_mono(const int16_t *mono, size_t n)
{
	static int16_t st[FRAME * 2];
	for (size_t i = 0; i < n; i++) {
		st[2 * i] = st[2 * i + 1] = mono[i];
	}
	esp_codec_dev_write(s_spk, st, n * 4);
}

/* Two short rising notes: somebody is about to talk, or the new volume */
static void chirp(void)
{
	int16_t pcm[FRAME];
	const int frames = 9; /* 180 ms */
	float phase = 0;
	for (int f = 0; f < frames; f++) {
		for (int i = 0; i < FRAME; i++) {
			int at = f * FRAME + i, half = frames * FRAME / 2, in = at % half;
			float env = fminf(1, fminf(in, half - in) / 160.0f);
			phase += 2 * (float)M_PI * (at < half ? 880 : 1175) / RATE;
			pcm[i] = (int16_t)(6000 * env * sinf(phase));
		}
		write_mono(pcm, FRAME);
	}
}

/* Three rising notes, twice, each fading like a bell (2 s) */
static void chime(void)
{
	static const float NOTE[] = {659.3f, 784.0f, 1046.5f};
	int16_t pcm[FRAME];
	const int note = RATE / 4;
	float phase = 0;
	for (int at = 0; at < 8 * note && !s_info.quiet;) {
		for (int i = 0; i < FRAME; i++, at++) {
			int k = at / note % 4, in = at % note;
			if (k == 3) { /* a rest, in which the last note dies away */
				k = 2;
				in += note;
			}
			float env = fminf(1, in / 80.0f) * expf(-in / (0.12f * RATE));
			phase += 2 * (float)M_PI * NOTE[k] / RATE;
			pcm[i] = (int16_t)(11000 * env * sinf(phase));
		}
		phase = fmodf(phase, 2 * (float)M_PI);
		write_mono(pcm, FRAME);
	}
}

static void silence(int frames)
{
	static const int16_t zero[FRAME];
	while (frames-- > 0) {
		write_mono(zero, FRAME);
	}
}

static void play(void)
{
	static int64_t last_end;
	bsp_feature_enable(BSP_FEATURE_SPEAKER, true);
	if (!open_codec(s_spk)) {
		ESP_LOGE(TAG, "speaker did not open");
		s_beep = s_chime = false;
		while (s_incoming) { /* throw it away rather than play it late */
			int16_t drop[64];
			xStreamBufferReceive(s_rx, drop, sizeof drop, pdMS_TO_TICKS(50));
		}
		return;
	}
	esp_codec_dev_set_out_vol(s_spk, s_info.volume);
	bool rang = s_chime;
	if (s_chime) {
		s_chime = false;
		chime();
	}
	if (s_beep || (s_incoming && !rang && esp_timer_get_time() - last_end > 10 * 1000000)) {
		s_beep = false;
		chirp();
	}
	int64_t t0 = esp_timer_get_time();
	while (s_incoming && xStreamBufferBytesAvailable(s_rx) < PREBUFFER && esp_timer_get_time() - t0 < 600000) {
		silence(1);
	}
	int16_t pcm[FRAME];
	int played = 0, gaps = 0;
	while (true) {
		size_t got = xStreamBufferReceive(s_rx, pcm, sizeof pcm, pdMS_TO_TICKS(40));
		if (got) {
			if (s_info.quiet) {
				continue; /* turned face down: stop now, not after the buffer */
			}
			write_mono(pcm, got / 2);
			played++;
		} else if (!s_incoming) {
			break;
		} else {
			silence(3); /* Wi-Fi hiccup: let a little build up again */
			gaps++;
		}
		if (s_beep) {
			s_beep = false;
			esp_codec_dev_set_out_vol(s_spk, s_info.volume);
		}
	}
	silence(6); /* pushes the last of it through the DMA buffers */
	esp_codec_dev_close(s_spk);
	bsp_feature_enable(BSP_FEATURE_SPEAKER, false);
	last_end = esp_timer_get_time();
	if (played) {
		ESP_LOGI(TAG, "played %.1f s, %d gaps", played * 0.02f, gaps);
	}
}

static void record(void)
{
	if (!open_codec(s_mic)) {
		ESP_LOGE(TAG, "microphones did not open");
		note("The microphones did not start");
		s_pressed = false;
		return;
	}
	esp_codec_dev_set_in_gain(s_mic, MIC_GAIN_DB);
	s_recording = true;
	ESP_LOGW(TAG, "microphones on");
	static int16_t st[FRAME * 2];
	int16_t pcm[FRAME];
	int frames = 0, peak_all = 0;
	float dc = 0;
	while (s_pressed && frames < MAX_TALK_S * 50) {
		if (esp_codec_dev_read(s_mic, st, sizeof st) != ESP_CODEC_DEV_OK) {
			note("The microphones stopped");
			break;
		}
		int peak = 0;
		for (int i = 0; i < FRAME; i++) {
			/* both slots are microphones that hear the same (measured: 0.95 correlation, no delay) */
			float both = (st[2 * i] + st[2 * i + 1]) / 2.0f;
			dc += (both - dc) * 0.002f;
			int v = (int)(both - dc);
			pcm[i] = v > 32767 ? 32767 : v < -32768 ? -32768 : v;
			peak = abs(v) > peak ? abs(v) : peak;
		}
		if (frames++ < 3) {
			continue; /* the codec's start-up click */
		}
		peak_all = peak > peak_all ? peak : peak_all;
		s_info.level = peak >= 32767 ? 100 : peak * 100 / 32767;
		if (xStreamBufferSpacesAvailable(s_tx) >= sizeof pcm) {
			xStreamBufferSend(s_tx, pcm, sizeof pcm, 0);
		}
	}
	s_pressed = false;
	esp_codec_dev_close(s_mic);
	s_info.level = 0;
	s_recording = false;
	ESP_LOGW(TAG, "microphones off after %.1f s, peak %d", frames * 0.02f, peak_all);
	xTaskNotifyGive(s_net);
}

static void audio_task(void *arg)
{
	while (true) {
		if (s_pressed || s_incoming || s_beep || s_chime || xStreamBufferBytesAvailable(s_rx)) {
			if (!s_spk) { /* first use; both codecs share one I2S port */
				s_spk = bsp_audio_codec_speaker_init();
				s_mic = bsp_audio_codec_microphone_init();
				bsp_feature_enable(BSP_FEATURE_SPEAKER, false);
			}
			if (s_pressed) {
				record();
			} else {
				play();
			}
			continue;
		}
		ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
	}
}

/* ---------- link to homepi: type (1), length (2, big-endian), payload; see talk.py ---------- */

static int s_sock = -1;

static bool send_frame(char kind, const void *data, size_t len)
{
	static uint8_t buf[3 + FRAME_BYTES];
	if (s_sock < 0 || len > FRAME_BYTES) {
		return false;
	}
	buf[0] = kind;
	buf[1] = len >> 8;
	buf[2] = len;
	if (len) {
		memcpy(buf + 3, data, len);
	}
	for (size_t at = 0; at < len + 3;) {
		int n = send(s_sock, buf + at, len + 3 - at, 0); /* gives up after SO_SNDTIMEO */
		if (n <= 0) {
			ESP_LOGW(TAG, "send: errno %d", errno);
			return false;
		}
		at += n;
	}
	return true;
}

static bool send_settings(void)
{
	char js[48];
	int n = snprintf(js, sizeof js, "{\"off\":%s,\"volume\":%d}", silent() ? "true" : "false", s_info.volume);
	return send_frame('H', js, n);
}

static bool link_open(void)
{
	char port[8];
	snprintf(port, sizeof port, "%d", HOMEPI_TALK_PORT);
	struct addrinfo hints = {.ai_family = AF_INET, .ai_socktype = SOCK_STREAM}, *ai = NULL;
	if (tab5_wifi_state() != WIFI_STATE_CONNECTED || getaddrinfo(creds_homepi(), port, &hints, &ai) != 0 || !ai) {
		return false;
	}
	int s = socket(ai->ai_family, ai->ai_socktype, 0);
	bool ok = false;
	if (s >= 0) {
		fcntl(s, F_SETFL, O_NONBLOCK);
		if (connect(s, ai->ai_addr, ai->ai_addrlen) == 0) {
			ok = true;
		} else if (errno == EINPROGRESS) {
			fd_set w;
			FD_ZERO(&w);
			FD_SET(s, &w);
			struct timeval tv = {.tv_sec = 4};
			int err = 0;
			socklen_t len = sizeof err;
			ok = select(s + 1, NULL, &w, NULL, &tv) == 1 && getsockopt(s, SOL_SOCKET, SO_ERROR, &err, &len) == 0 && err == 0;
		}
	}
	freeaddrinfo(ai);
	if (!ok) {
		if (s >= 0) {
			close(s);
		}
		return false;
	}
	fcntl(s, F_SETFL, 0);
	int one = 1;
	setsockopt(s, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
	struct timeval tv = {.tv_sec = 3};
	setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
	s_sock = s;
	s_settings_changed = false;
	if (!send_settings()) {
		close(s);
		s_sock = -1;
		return false;
	}
	s_info.connected = true;
	ESP_LOGI(TAG, "connected to homepi");
	return true;
}

static void link_close(const char *why)
{
	if (s_sock >= 0) {
		close(s_sock);
		s_sock = -1;
		ESP_LOGI(TAG, "link closed (%s)", why);
	}
	s_info.connected = false;
	s_info.listeners = 0;
	s_incoming = false;
	if (s_pressed) {
		s_pressed = false;
		note("Lost the connection to homepi");
	}
}

/* We pressed Talk and cannot */
static void refused(const char *why)
{
	s_pressed = false;
	if (strcmp(why, "nobody") == 0) {
		note("Nobody has the page open. Pandora will pass it on.");
		static int64_t told;
		if (!told || esp_timer_get_time() - told > 5LL * 60 * 1000000) { /* one alert for a series of tries */
			told = esp_timer_get_time();
			events_add("talk_call", "Someone pressed Talk, nobody had the page open");
		}
	} else {
		note(strcmp(why, "busy") == 0 ? "Wait, someone is talking" : "Stopped after 2 minutes or no sound");
	}
}

static void handle(char kind, uint8_t *data, size_t len)
{
	char text[96];
	size_t n = len < sizeof text - 1 ? len : sizeof text - 1;
	memcpy(text, data, n);
	text[n] = 0;
	switch (kind) {
	case 'S': {
		cJSON *j = cJSON_Parse(text);
		const cJSON *l = cJSON_GetObjectItem(j, "listeners");
		if (cJSON_IsNumber(l)) {
			s_info.listeners = l->valueint;
		}
		cJSON_Delete(j);
		break;
	}
	case 'B':
		if (silent()) {
			break; /* homepi does not send it either */
		}
		portENTER_CRITICAL(&s_mux);
		strlcpy(s_info.who, text, sizeof s_info.who);
		s_info.note[0] = 0;
		portEXIT_CRITICAL(&s_mux);
		s_active_at = esp_timer_get_time();
		s_incoming = true;
		xTaskNotifyGive(s_audio);
		break;
	case 'A':
		if (s_incoming && len % 2 == 0 && xStreamBufferSpacesAvailable(s_rx) >= len) {
			xStreamBufferSend(s_rx, data, len, 0);
			s_active_at = esp_timer_get_time();
		}
		break;
	case 'E': s_incoming = false; break;
	case 'N': refused(text); break;
	case 'P': send_frame('P', NULL, 0); break;
	default: break; /* 'G': go ahead, we already are */
	}
}

static void net_task(void *arg)
{
	uint8_t *in = heap_caps_malloc(3 + MAX_PAYLOAD, MALLOC_CAP_SPIRAM);
	size_t have = 0;
	bool talking = false, full_wifi = false;
	int64_t heard = 0;
	uint8_t pcm[FRAME_BYTES];
	while (true) {
		int64_t now = esp_timer_get_time();
		bool active = s_pressed || s_recording || s_incoming || talking;
		if (active) {
			s_active_at = now;
		}
		bool want_full = active || (s_active_at && now - s_active_at < FULL_WIFI_S * 1000000LL);
		if (want_full != full_wifi) {
			full_wifi = want_full;
			power_voice(full_wifi);
		}

		if (s_sock < 0) {
			have = 0;
			talking = false;
			if (s_wake || s_pressed) {
				s_wake = false;
				if (link_open()) {
					heard = esp_timer_get_time();
				} else if (s_pressed) {
					s_pressed = false;
					note("homepi does not answer");
				}
			} else {
				while (!s_recording && xStreamBufferReceive(s_tx, pcm, sizeof pcm, 0)) {
				} /* speech that never got through */
				ulTaskNotifyTake(pdTRUE, full_wifi ? pdMS_TO_TICKS(1000) : portMAX_DELAY);
			}
			continue;
		}
		s_wake = false;

		if (s_settings_changed) {
			s_settings_changed = false;
			if (!send_settings()) {
				link_close("send");
				continue;
			}
		}

		/* ours: T, audio, E */
		bool ok = true;
		if (s_pressed && !talking) {
			talking = true;
			ok = send_frame('T', NULL, 0);
		}
		size_t n;
		while (ok && talking && (n = xStreamBufferReceive(s_tx, pcm, sizeof pcm, 0)) > 0) {
			ok = send_frame('A', pcm, n);
		}
		if (ok && talking && !s_pressed && !s_recording && xStreamBufferIsEmpty(s_tx)) {
			talking = false;
			ok = send_frame('E', NULL, 0);
		}
		if (!ok) {
			link_close("send");
			continue;
		}

		/* theirs; short waits while we talk, so our audio leaves on time, and long ones otherwise */
		fd_set r;
		FD_ZERO(&r);
		FD_SET(s_sock, &r);
		struct timeval tv = {.tv_usec = talking ? 10000 : 100000};
		if (select(s_sock + 1, &r, NULL, NULL, &tv) == 1) {
			int got = recv(s_sock, in + have, 3 + MAX_PAYLOAD - have, 0);
			if (got <= 0) {
				link_close(got == 0 ? "homepi hung up" : "receive");
				continue;
			}
			heard = esp_timer_get_time();
			have += got;
			size_t at = 0;
			while (have - at >= 3) {
				size_t len = in[at + 1] << 8 | in[at + 2];
				if (len > MAX_PAYLOAD) {
					link_close("bad frame");
					break;
				}
				if (have - at < 3 + len) {
					break;
				}
				handle((char)in[at], in + at + 3, len);
				at += 3 + len;
			}
			memmove(in, in + at, have - at);
			have -= at;
		} else if (esp_timer_get_time() - heard > LINK_SILENT_S * 1000000LL) {
			link_close("silent");
		}
	}
}

void talk_start(void)
{
	nvs_handle_t h;
	if (nvs_open("talk", NVS_READONLY, &h) == ESP_OK) {
		uint8_t v;
		if (nvs_get_u8(h, "vol", &v) == ESP_OK && v >= 10 && v <= 100) {
			s_info.volume = v;
		}
		if (nvs_get_u8(h, "off", &v) == ESP_OK) {
			s_info.off = v;
		}
		nvs_close(h);
	}
	s_rx = xStreamBufferCreateWithCaps(STREAM_SIZE, 1, MALLOC_CAP_SPIRAM);
	s_tx = xStreamBufferCreateWithCaps(STREAM_SIZE, 1, MALLOC_CAP_SPIRAM);
	if (!s_rx || !s_tx || xTaskCreate(audio_task, "talk_audio", 5120, NULL, 7, &s_audio) != pdPASS ||
	    xTaskCreate(net_task, "talk_net", 5120, NULL, 6, &s_net) != pdPASS) {
		ESP_LOGE(TAG, "no memory");
	}
}
