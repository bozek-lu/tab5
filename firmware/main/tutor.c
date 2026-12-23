#include "tutor.h"

#include <stdlib.h>
#include <string.h>

#include "bsp/m5stack_tab5.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "homepi.h"
#include "offline.h"
#include "usb_midi_host.h"

static const char *TAG = "tutor";

/* EZ-310 Functions 042/043 (Light Part 1 and 2), factory settings: channel 1 and 2 */
#define RIGHT_CH 0
#define LEFT_CH  1
#define CHORD_MS 60 /* notes starting closer than this are one step */
#define ECHO_US  20000 /* a "press" this soon after we lit the key is the piano echoing us */

typedef struct {
	uint32_t t;
	uint64_t right, left;
} step_t;

typedef enum { OP_KEY_DOWN, OP_KEY_UP, OP_START, OP_STOP, OP_RESTART, OP_BACK, OP_HANDS, OP_KEYBOARD, OP_TEST, OP_RELEASE } op_t;

typedef struct {
	uint8_t op;
	int8_t arg;
	int64_t at;
} cmd_t;

static QueueHandle_t s_queue;
static SemaphoreHandle_t s_released;
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static tutor_info_t s_info; /* written by the tutor task under s_mux */
static char s_file[160];    /* what to load, under s_mux */

/* Only the tutor task below */
static song_t s_song; /* replaced with the LVGL lock held: the screen draws it */
static step_t *s_steps;
static bool s_loaded;
static int64_t s_lit_at[128];
static uint64_t s_lit[2]; /* per channel */

/* ---------- lights ---------- */

static void send3(uint8_t a, uint8_t b, uint8_t c)
{
	const uint8_t m[3] = {a, b, c};
	esp_err_t err = usb_midi_host_send(m, 3, 100);
	if (err != ESP_OK && usb_midi_host_connected()) {
		ESP_LOGW(TAG, "to the piano: %s", esp_err_to_name(err));
	}
}

static void light(int ch, uint64_t keys)
{
	for (int n = SONG_LOW; n <= SONG_HIGH; n++) {
		if (keys & tutor_bit(n)) {
			s_lit_at[n] = esp_timer_get_time();
			send3(0x90 | ch, n, 80);
		}
	}
	s_lit[ch] |= keys;
}

static void lights_off(void)
{
	for (int ch = 0; ch < 2; ch++) {
		for (int n = SONG_LOW; n <= SONG_HIGH; n++) {
			if (s_lit[ch] & tutor_bit(n)) {
				send3(0x80 | ch, n, 0);
			}
		}
		s_lit[ch] = 0;
	}
}

/* Notes on the light channels also sound: at volume 0 the keys only light */
static void light_volume(int v)
{
	send3(0xB0 | RIGHT_CH, 7, v);
	send3(0xB0 | LEFT_CH, 7, v);
}

static void test_lights(void)
{
	static const uint8_t scale[] = {0, 2, 4, 5, 7, 9, 11, 12};
	lights_off();
	for (int ch = 0; ch < 2; ch++) {
		for (size_t i = 0; i < sizeof scale && usb_midi_host_connected(); i++) {
			light(ch, tutor_bit((ch == RIGHT_CH ? 60 : 48) + scale[i]));
			vTaskDelay(pdMS_TO_TICKS(250));
			lights_off();
		}
	}
}

/* ---------- song ---------- */

static void show_step(void)
{
	lights_off();
	portENTER_CRITICAL(&s_mux);
	s_info.struck = 0;
	bool playing = s_info.state == TUTOR_PLAYING && s_info.step < s_info.steps;
	step_t s = playing ? s_steps[s_info.step] : (step_t){.t = s_info.state == TUTOR_DONE ? s_song.duration : 0};
	s_info.right = s.right;
	s_info.left = s.left;
	s_info.t = s.t;
	portEXIT_CRITICAL(&s_mux);
	light(RIGHT_CH, s.right);
	light(LEFT_CH, s.left);
}

/* Chords of the chosen hands; keeps the place in the song */
static void prepare(bool from_start)
{
	tutor_hands_t hands = s_info.hands;
	uint32_t at = from_start ? 0 : s_info.t;
	int n = 0, step = 0;
	for (int i = 0; i < s_song.n; i++) {
		const song_note_t *x = &s_song.notes[i];
		if (hands != HANDS_BOTH && (hands == HANDS_RIGHT) != (x->hand == HAND_RIGHT)) {
			continue;
		}
		if (n == 0 || x->t - s_steps[n - 1].t >= CHORD_MS) {
			step += x->t < at;
			s_steps[n++] = (step_t){.t = x->t};
		}
		step_t *s = &s_steps[n - 1];
		uint64_t bit = tutor_bit(x->note);
		if (!((s->right | s->left) & bit)) {
			*(x->hand == HAND_RIGHT ? &s->right : &s->left) |= bit;
		}
	}
	portENTER_CRITICAL(&s_mux);
	s_info.steps = n;
	s_info.step = step < n ? step : 0;
	s_info.state = n ? TUTOR_PLAYING : TUTOR_EMPTY;
	if (s_info.step == 0) {
		s_info.good = s_info.bad = 0;
	}
	portEXIT_CRITICAL(&s_mux);
	show_step();
}

static void set_state(tutor_state_t st)
{
	portENTER_CRITICAL(&s_mux);
	s_info.state = st;
	s_info.step = s_info.steps = 0;
	s_info.good = s_info.bad = 0;
	s_info.t = 0;
	portEXIT_CRITICAL(&s_mux);
	show_step();
}

static void load(void)
{
	char file[sizeof s_file];
	portENTER_CRITICAL(&s_mux);
	memcpy(file, s_file, sizeof file);
	portEXIT_CRITICAL(&s_mux);
	s_loaded = false;
	set_state(TUTOR_LOADING);

	size_t size = 0;
	uint8_t *data = offline_song(file, &size); /* the SD card's copy: at once, and without homepi */
	song_t song = {0};
	bool ok = data && song_parse(data, size, &song), card = ok;
	if (!ok) {
		song_free(&song);
		free(data);
		data = homepi_song(file, &size);
		ok = data && song_parse(data, size, &song);
	}
	free(data);
	step_t *steps = ok ? heap_caps_malloc(song.n * sizeof *steps, MALLOC_CAP_SPIRAM) : NULL;
	if (!steps) {
		song_free(&song);
		ESP_LOGW(TAG, "%s: %s", file, data ? "not a usable MIDI file" : "not loaded");
		set_state(TUTOR_FAILED);
		return;
	}
	bsp_display_lock(0);
	song_free(&s_song);
	s_song = song;
	bsp_display_unlock();
	free(s_steps);
	s_steps = steps;
	s_loaded = true;
	prepare(true);
	ESP_LOGI(TAG, "%s (%s): %d notes, %d steps, %lu s", file, card ? "card" : "homepi", s_song.n, s_info.steps,
	         (unsigned long)(s_song.duration / 1000));
}

static void key_down(int note, int64_t at)
{
	if (s_info.state != TUTOR_PLAYING || at - s_lit_at[note] < ECHO_US) {
		return;
	}
	uint64_t bit = tutor_bit(note), wanted = s_info.right | s_info.left;
	bool right = (wanted & bit) != 0, next = false, done = false;
	portENTER_CRITICAL(&s_mux);
	if (right) {
		s_info.good += !(s_info.struck & bit);
		s_info.struck |= bit;
		s_info.ok |= bit;
		next = s_info.struck == wanted;
		s_info.step += next;
		done = s_info.step >= s_info.steps;
		s_info.state = done ? TUTOR_DONE : TUTOR_PLAYING;
	} else {
		s_info.bad++;
		s_info.wrong |= bit;
	}
	portEXIT_CRITICAL(&s_mux);
	if (next) {
		show_step();
	}
	if (done) {
		ESP_LOGI(TAG, "finished: %lu right, %lu wrong", (unsigned long)s_info.good, (unsigned long)s_info.bad);
	}
}

static void tutor_task(void *arg)
{
	cmd_t c;
	while (true) {
		if (xQueueReceive(s_queue, &c, portMAX_DELAY) != pdTRUE) {
			continue;
		}
		switch ((op_t)c.op) {
		case OP_KEY_DOWN:
			key_down(c.arg, c.at);
			break;
		case OP_KEY_UP:
			portENTER_CRITICAL(&s_mux);
			s_info.ok &= ~tutor_bit(c.arg);
			s_info.wrong &= ~tutor_bit(c.arg);
			portEXIT_CRITICAL(&s_mux);
			break;
		case OP_START:
			load();
			break;
		case OP_STOP:
			s_loaded = false;
			set_state(TUTOR_OFF);
			break;
		case OP_RESTART:
			if (s_loaded) {
				prepare(true);
			}
			break;
		case OP_BACK:
			if (s_loaded && s_info.steps) {
				portENTER_CRITICAL(&s_mux);
				s_info.step = s_info.step > c.arg ? s_info.step - c.arg : 0;
				s_info.state = TUTOR_PLAYING;
				portEXIT_CRITICAL(&s_mux);
				show_step();
			}
			break;
		case OP_HANDS:
			portENTER_CRITICAL(&s_mux);
			s_info.hands = (tutor_hands_t)c.arg;
			portEXIT_CRITICAL(&s_mux);
			if (s_loaded) {
				prepare(s_info.state == TUTOR_DONE);
			}
			break;
		case OP_KEYBOARD:
			portENTER_CRITICAL(&s_mux);
			s_info.ok = s_info.wrong = 0;
			portEXIT_CRITICAL(&s_mux);
			s_lit[0] = s_lit[1] = 0;
			if (c.arg) {
				light_volume(0);
				light(RIGHT_CH, s_info.right & ~s_info.struck);
				light(LEFT_CH, s_info.left & ~s_info.struck);
			}
			break;
		case OP_TEST:
			test_lights();
			light(RIGHT_CH, s_info.right);
			light(LEFT_CH, s_info.left);
			break;
		case OP_RELEASE:
			s_loaded = false;
			set_state(TUTOR_OFF);
			if (usb_midi_host_connected()) {
				light_volume(100);
				vTaskDelay(pdMS_TO_TICKS(20)); /* the last one is still on its way */
			}
			xSemaphoreGive(s_released);
			break;
		}
	}
}

/* ---------- from other tasks ---------- */

static void post(op_t op, int arg)
{
	cmd_t c = {.op = op, .arg = (int8_t)arg, .at = esp_timer_get_time()};
	if (s_queue && xQueueSend(s_queue, &c, 0) != pdTRUE) {
		ESP_LOGW(TAG, "busy, dropped %d", op);
	}
}

void tutor_init(void)
{
	if (s_queue) {
		return;
	}
	s_released = xSemaphoreCreateBinary();
	s_queue = xQueueCreateWithCaps(64, sizeof(cmd_t), MALLOC_CAP_SPIRAM);
	/* Above the screen's task (4), so drawing never delays the lights. PSRAM stack: no flash writes in here. */
	if (!s_released || !s_queue ||
	    xTaskCreatePinnedToCoreWithCaps(tutor_task, "tutor", 8192, NULL, 6, NULL, tskNO_AFFINITY, MALLOC_CAP_SPIRAM) != pdPASS) {
		ESP_LOGE(TAG, "no memory");
	}
}

void tutor_start(const char *file)
{
	portENTER_CRITICAL(&s_mux);
	strlcpy(s_file, file, sizeof s_file);
	portEXIT_CRITICAL(&s_mux);
	post(OP_START, 0);
}

void tutor_stop(void)
{
	post(OP_STOP, 0);
}

void tutor_restart(void)
{
	post(OP_RESTART, 0);
}

void tutor_back(int steps)
{
	post(OP_BACK, steps);
}

void tutor_set_hands(tutor_hands_t h)
{
	post(OP_HANDS, h);
}

void tutor_key(int note, bool down)
{
	post(down ? OP_KEY_DOWN : OP_KEY_UP, note);
}

void tutor_keyboard(bool connected)
{
	post(OP_KEYBOARD, connected);
}

void tutor_test_lights(void)
{
	post(OP_TEST, 0);
}

void tutor_release_keyboard(void)
{
	if (s_released) {
		xSemaphoreTake(s_released, 0);
		post(OP_RELEASE, 0);
		xSemaphoreTake(s_released, pdMS_TO_TICKS(1500));
	}
}

tutor_info_t tutor_info(void)
{
	portENTER_CRITICAL(&s_mux);
	tutor_info_t i = s_info;
	portEXIT_CRITICAL(&s_mux);
	return i;
}

const song_t *tutor_song(void)
{
	return &s_song;
}
