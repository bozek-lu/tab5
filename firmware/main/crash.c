#include "crash.h"

#include <dirent.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#include "bsp/m5stack_tab5.h"
#include "esp_app_desc.h"
#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_private/panic_internal.h"
#include "esp_rom_sys.h"
#include "esp_system.h"
#include "esp_task_wdt.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "hal/uart_hal.h"
#include "sdcard.h"

static const char *TAG = "crash";

#define MAGIC        0x54354352u /* "T5CR"; change it when keep_t changes */
#define LOG_TAIL     (12 * 1024)
#define PANIC_TEXT   3072
#define HISTORY      8
#define QUICK_S      120 /* a crash this soon after starting counts as part of a crash loop */
#define REPORT_DIR   BSP_SD_MOUNT_POINT "/tab5/crashes"
#define KEEP_REPORTS 30

typedef struct {
	uint8_t reason;    /* esp_reset_reason_t that began this start */
	uint8_t raw;       /* hardware reset reason (soc_reset_reason_t) */
	uint32_t uptime;   /* seconds reached, from the heartbeat */
	int64_t time;      /* Unix time at the last heartbeat, 0 without a clock */
	uint32_t free_internal, min_internal, largest_internal, free_psram;
	char version[32];
} start_t;

/* Lives in LP memory: survives every reset but a power-on, and is not cached (a reset loses nothing) */
typedef struct {
	uint32_t magic;
	uint32_t starts;           /* since the last power-on; hist[(starts - 1) % HISTORY] is this start */
	start_t hist[HISTORY];
	uint32_t twdt_uptime;      /* last task watchdog warning (0 = none), and which tasks */
	char twdt[160];
	uint32_t panic_len;
	char panic[PANIC_TEXT];
	uint32_t log_head;
	uint32_t log_full;
	char log[LOG_TAIL];
} keep_t;

static RTC_NOINIT_ATTR keep_t s_keep;

/* What the previous start left behind (PSRAM copy, so this start can overwrite s_keep) */
static keep_t *s_prev;
static bool s_crashed;
static uint32_t s_event_seq;
static char s_summary[96];
static char *s_report;
static portMUX_TYPE s_lock = portMUX_INITIALIZER_UNLOCKED;
static volatile bool s_in_panic;

static start_t *cur(void)
{
	return &s_keep.hist[(s_keep.starts - 1) % HISTORY];
}

static bool is_crash(esp_reset_reason_t r)
{
	return r == ESP_RST_PANIC || r == ESP_RST_INT_WDT || r == ESP_RST_TASK_WDT || r == ESP_RST_WDT ||
	       r == ESP_RST_CPU_LOCKUP || r == ESP_RST_BROWNOUT || r == ESP_RST_PWR_GLITCH;
}

static const char *reason_words(esp_reset_reason_t r)
{
	switch (r) {
	case ESP_RST_POWERON: return "power on";
	case ESP_RST_SW: return "restart";
	case ESP_RST_PANIC: return "crash";
	case ESP_RST_INT_WDT: return "interrupt watchdog";
	case ESP_RST_TASK_WDT: return "task watchdog";
	case ESP_RST_WDT: return "hardware watchdog";
	case ESP_RST_CPU_LOCKUP: return "CPU lockup";
	case ESP_RST_BROWNOUT: return "power dip";
	case ESP_RST_PWR_GLITCH: return "power glitch";
	case ESP_RST_DEEPSLEEP: return "wake-up";
	case ESP_RST_USB: return "USB reset";
	case ESP_RST_JTAG: return "debugger reset";
	default: return "unknown reason";
	}
}

/* ESP32-P4 hardware reset reasons (soc/reset_reasons.h) */
static const char *raw_words(int raw)
{
	switch (raw) {
	case 0x01: return "CHIP_POWER_ON";
	case 0x03: return "CORE_SW";
	case 0x05: return "CORE_PMU_PWR_DOWN";
	case 0x07: return "CORE_MWDT (timer-group watchdog reset the core)";
	case 0x09: return "CORE_RWDT (RTC watchdog reset the core)";
	case 0x0B: return "CPU_MWDT (timer-group watchdog reset a CPU)";
	case 0x0C: return "CPU_SW";
	case 0x0D: return "CPU_RWDT (RTC watchdog reset a CPU)";
	case 0x0F: return "SYS_BROWN_OUT";
	case 0x10: return "SYS_RWDT (RTC watchdog reset the system)";
	case 0x12: return "SYS_SUPER_WDT";
	case 0x13: return "CORE_PWR_GLITCH";
	case 0x14: return "CORE_EFUSE_CRC";
	case 0x16: return "CORE_USB_JTAG";
	case 0x17: return "CORE_USB_UART";
	case 0x18: return "CPU_JTAG";
	case 0x1A: return "CPU_LOCKUP";
	case 0x1B: return "SYS_PSDET (power supply glitch)";
	default: return "?";
	}
}

static void duration(uint32_t s, char *out, size_t size)
{
	if (s >= 86400) {
		snprintf(out, size, "%lu d %lu h", (unsigned long)(s / 86400), (unsigned long)(s % 86400 / 3600));
	} else if (s >= 3600) {
		snprintf(out, size, "%lu h %lu min", (unsigned long)(s / 3600), (unsigned long)(s % 3600 / 60));
	} else if (s >= 60) {
		snprintf(out, size, "%lu min %lu s", (unsigned long)(s / 60), (unsigned long)(s % 60));
	} else {
		snprintf(out, size, "%lu s", (unsigned long)s);
	}
}

/* ---------- capture ---------- */

void crash_log(const char *text, size_t len)
{
	if (s_keep.magic != MAGIC) {
		return;
	}
	portENTER_CRITICAL_SAFE(&s_lock);
	uint32_t head = s_keep.log_head % LOG_TAIL;
	for (size_t i = 0; i < len; i++) {
		s_keep.log[head++] = text[i];
		if (head == LOG_TAIL) {
			head = 0;
			s_keep.log_full = 1;
		}
	}
	s_keep.log_head = head;
	portEXIT_CRITICAL_SAFE(&s_lock);
}

/* The panic handler prints through uart_hal_write_txfifo (another object file, so the linker's --wrap reaches
 * it): while a panic is being handled, keep a copy of every character. Runs with caches possibly off: IRAM code,
 * LP memory only. */
extern void __real_esp_panic_handler(panic_info_t *info);
extern void __real_uart_hal_write_txfifo(uart_hal_context_t *hal, const uint8_t *buf, uint32_t data_size,
                                         uint32_t *write_size);

void IRAM_ATTR __wrap_esp_panic_handler(panic_info_t *info)
{
	s_in_panic = true;
	__real_esp_panic_handler(info);
}

void IRAM_ATTR __wrap_uart_hal_write_txfifo(uart_hal_context_t *hal, const uint8_t *buf, uint32_t data_size,
                                            uint32_t *write_size)
{
	if (s_in_panic && s_keep.magic == MAGIC) {
		for (uint32_t i = 0; i < data_size && s_keep.panic_len < PANIC_TEXT; i++) {
			s_keep.panic[s_keep.panic_len++] = (char)buf[i];
		}
	}
	__real_uart_hal_write_txfifo(hal, buf, data_size, write_size);
}

/* The task watchdog only warns (it does not restart): note which tasks were stuck, in case a crash follows */
static void twdt_msg(void *opaque, const char *msg)
{
	if (strncmp(msg, "Task watchdog", 13) == 0) {
		return; /* the caption; keep the room for task names */
	}
	size_t used = strnlen(s_keep.twdt, sizeof s_keep.twdt);
	strlcpy(s_keep.twdt + used, msg, sizeof s_keep.twdt - used);
}

void esp_task_wdt_isr_user_handler(void)
{
	if (s_keep.magic != MAGIC) {
		return;
	}
	s_keep.twdt[0] = '\0';
	s_keep.twdt_uptime = (uint32_t)(esp_timer_get_time() / 1000000);
	esp_task_wdt_print_triggered_tasks(twdt_msg, NULL, NULL);
}

static void heartbeat(void *arg)
{
	static uint32_t twdt_seen;
	start_t *c = cur();
	c->uptime = (uint32_t)(esp_timer_get_time() / 1000000);
	time_t now = time(NULL);
	c->time = now > 1700000000 ? (int64_t)now : 0;
	c->free_internal = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
	c->min_internal = heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL);
	c->largest_internal = heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL);
	c->free_psram = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
	if (s_keep.twdt_uptime && s_keep.twdt_uptime != twdt_seen) {
		twdt_seen = s_keep.twdt_uptime;
		/* the watchdog's own lines go to the serial port only; repeat them for /log */
		ESP_LOGW(TAG, "task watchdog at %lu s: %s", (unsigned long)twdt_seen, s_keep.twdt);
	}
}

/* ---------- start ---------- */

void crash_init(void)
{
	esp_reset_reason_t reason = esp_reset_reason();
	int raw = (int)esp_rom_get_reset_reason(0);
	bool valid = s_keep.magic == MAGIC && s_keep.starts > 0 && s_keep.log_head < LOG_TAIL &&
	             s_keep.panic_len <= PANIC_TEXT && reason != ESP_RST_POWERON;
	if (valid) {
		s_prev = heap_caps_malloc(sizeof(keep_t), MALLOC_CAP_SPIRAM);
		if (s_prev) {
			memcpy(s_prev, &s_keep, sizeof(keep_t));
		}
	} else {
		memset(&s_keep, 0, sizeof s_keep);
	}
	/* this start */
	s_keep.magic = MAGIC;
	s_keep.starts++;
	start_t *c = cur();
	memset(c, 0, sizeof *c);
	c->reason = (uint8_t)reason;
	c->raw = (uint8_t)raw;
	strlcpy(c->version, esp_app_get_description()->version, sizeof c->version);
	s_keep.panic_len = 0;
	s_keep.log_head = 0;
	s_keep.log_full = 0;
	s_keep.twdt_uptime = 0;
	s_keep.twdt[0] = '\0';

	s_crashed = s_prev && is_crash(reason);
	if (s_crashed) {
		const start_t *last = &s_prev->hist[(s_prev->starts - 1) % HISTORY];
		char up[24];
		duration(last->uptime, up, sizeof up);
		/* crashes in a row, each soon after its start: the starts before this one, newest first */
		int quick = 0;
		for (uint32_t n = s_prev->starts; n > 0 && s_prev->starts - n < HISTORY; n--) {
			const start_t *s = &s_prev->hist[(n - 1) % HISTORY];
			bool ended_in_crash = n == s_prev->starts ? true
			                                          : is_crash(s_prev->hist[n % HISTORY].reason);
			if (!ended_in_crash || s->uptime >= QUICK_S) {
				break;
			}
			quick++;
		}
		int len = snprintf(s_summary, sizeof s_summary, "%s after %s up", reason_words(reason), up);
		if (quick >= 2 && len > 0 && len < (int)sizeof s_summary) {
			snprintf(s_summary + len, sizeof s_summary - len, ", %d quick crashes in a row", quick);
		}
	} else {
		strlcpy(s_summary, reason_words(reason), sizeof s_summary);
	}

	static esp_timer_handle_t timer;
	const esp_timer_create_args_t args = {.callback = heartbeat, .name = "crash_beat"};
	if (esp_timer_create(&args, &timer) == ESP_OK) {
		esp_timer_start_periodic(timer, 2 * 1000000);
	}
	heartbeat(NULL);
}

bool crash_happened(void)
{
	return s_crashed;
}

const char *crash_summary(void)
{
	return s_summary;
}

void crash_set_event(uint32_t seq)
{
	s_event_seq = seq;
}

/* ---------- report ---------- */

static size_t appendf(char *buf, size_t size, size_t used, const char *fmt, ...) __attribute__((format(printf, 4, 5)));
static size_t appendf(char *buf, size_t size, size_t used, const char *fmt, ...)
{
	if (used >= size - 1) {
		return used;
	}
	va_list ap;
	va_start(ap, fmt);
	int n = vsnprintf(buf + used, size - used, fmt, ap);
	va_end(ap);
	if (n < 0) {
		return used;
	}
	return used + n < size ? used + n : size - 1;
}

static void when(int64_t t, char *out, size_t size)
{
	if (!t) {
		strlcpy(out, "clock not set", size);
		return;
	}
	time_t tt = (time_t)t;
	struct tm tm;
	localtime_r(&tt, &tm);
	strftime(out, size, "%Y-%m-%d %H:%M:%S", &tm);
}

static void build_report(void)
{
	if (!s_crashed || s_report) {
		return;
	}
	const size_t size = PANIC_TEXT + LOG_TAIL + 4096;
	char *r = heap_caps_malloc(size, MALLOC_CAP_SPIRAM);
	if (!r) {
		return;
	}
	const start_t *last = &s_prev->hist[(s_prev->starts - 1) % HISTORY];
	const start_t *now = cur();
	char a[40], b[40];
	size_t u = 0;
	u = appendf(r, size, u, "Tab5 crash report (event #%lu)\n\n", (unsigned long)s_event_seq);
	u = appendf(r, size, u, "Ended by:        %s (hardware reset reason 0x%02x %s)\n", reason_words(now->reason),
	            now->raw, raw_words(now->raw));
	duration(last->uptime, a, sizeof a);
	when(last->time, b, sizeof b);
	u = appendf(r, size, u, "Firmware:        %s\n", last->version);
	u = appendf(r, size, u, "Had been up:     %s (last sign of life %s; checked every 2 s)\n", a, b);
	u = appendf(r, size, u,
	            "Memory then:     internal %lu free, lowest %lu, largest block %lu; PSRAM %lu free\n",
	            (unsigned long)last->free_internal, (unsigned long)last->min_internal,
	            (unsigned long)last->largest_internal, (unsigned long)last->free_psram);
	if (s_prev->twdt_uptime) {
		duration(s_prev->twdt_uptime, a, sizeof a);
		u = appendf(r, size, u, "Task watchdog:   warned at %s up: %s\n", a, s_prev->twdt);
	} else {
		u = appendf(r, size, u, "Task watchdog:   no warning during that start\n");
	}
	u = appendf(r, size, u, "\nStarts since power-on (newest first; how each began, how long it ran):\n");
	for (uint32_t n = s_prev->starts; n > 0 && s_prev->starts - n < HISTORY; n--) {
		const start_t *s = &s_prev->hist[(n - 1) % HISTORY];
		duration(s->uptime, a, sizeof a);
		when(s->time, b, sizeof b);
		u = appendf(r, size, u, "  %-20s ran %-12s until %s, lowest internal %lu, %s\n", reason_words(s->reason), a,
		            b, (unsigned long)s->min_internal, s->version);
	}
	u = appendf(r, size, u, "\nPanic output:\n");
	if (s_prev->panic_len) {
		u = appendf(r, size, u, "%.*s\n", (int)s_prev->panic_len, s_prev->panic);
		u = appendf(r, size, u,
		            "(decode addresses with riscv32-esp-elf-addr2line -pfiaC -e tab5.elf <address> using the ELF of "
		            "that build)\n");
	} else {
		u = appendf(r, size, u,
		            "  none: the processor stopped so hard that the panic handler never ran (a watchdog reset it)\n");
	}
	u = appendf(r, size, u, "\nLast log lines before it ended:\n");
	const char *log = s_prev->log;
	size_t head = s_prev->log_head, n1 = 0, n2 = head;
	if (s_prev->log_full) {
		n1 = LOG_TAIL - head; /* older part: from head to the end, then the start up to head */
	}
	/* skip the first, probably cut, line */
	const char *p1 = log + head, *p2 = log;
	if (n1) {
		const char *nl = memchr(p1, '\n', n1);
		if (nl) {
			n1 -= (size_t)(nl + 1 - p1);
			p1 = nl + 1;
		} else {
			n1 = 0;
			const char *nl2 = memchr(p2, '\n', n2);
			if (nl2) {
				n2 -= (size_t)(nl2 + 1 - p2);
				p2 = nl2 + 1;
			}
		}
	}
	u = appendf(r, size, u, "%.*s%.*s", (int)n1, p1, (int)n2, p2);
	s_report = r;
}

static int cmp_u32(const void *a, const void *b)
{
	uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b;
	return x < y ? -1 : x > y;
}

/* report numbers on the card, sorted; *count set, free() the result */
static uint32_t *list_reports(int *count)
{
	*count = 0;
	DIR *dir = opendir(REPORT_DIR);
	if (!dir) {
		return NULL;
	}
	int cap = 64;
	uint32_t *nums = malloc(cap * sizeof *nums);
	struct dirent *e;
	while (nums && (e = readdir(dir)) != NULL) {
		char *end;
		unsigned long v = strtoul(e->d_name, &end, 10);
		if (end == e->d_name || strcmp(end, ".txt") != 0) {
			continue;
		}
		if (*count == cap) {
			uint32_t *more = realloc(nums, (cap *= 2) * sizeof *nums);
			if (!more) {
				break;
			}
			nums = more;
		}
		nums[(*count)++] = (uint32_t)v;
	}
	closedir(dir);
	if (nums) {
		qsort(nums, *count, sizeof *nums, cmp_u32);
	}
	return nums;
}

void crash_sd_ready(void)
{
	if (!s_crashed || !sdcard_mounted()) {
		return;
	}
	build_report();
	if (!s_report) {
		return;
	}
	mkdir(BSP_SD_MOUNT_POINT "/tab5", 0775);
	mkdir(REPORT_DIR, 0775);
	char path[64];
	snprintf(path, sizeof path, REPORT_DIR "/%lu.txt", (unsigned long)s_event_seq);
	FILE *f = fopen(path, "w");
	if (f) {
		fputs(s_report, f);
		fclose(f);
		ESP_LOGI(TAG, "report saved: %s", path);
	}
	int count;
	uint32_t *nums = list_reports(&count);
	for (int i = 0; nums && i < count - KEEP_REPORTS; i++) {
		snprintf(path, sizeof path, REPORT_DIR "/%lu.txt", (unsigned long)nums[i]);
		remove(path);
	}
	free(nums);
}

char *crash_latest_report(void)
{
	build_report();
	if (s_report) {
		return strdup(s_report);
	}
	if (!sdcard_mounted()) {
		return NULL;
	}
	int count;
	uint32_t *nums = list_reports(&count);
	char *out = NULL;
	if (nums && count) {
		char path[64];
		snprintf(path, sizeof path, REPORT_DIR "/%lu.txt", (unsigned long)nums[count - 1]);
		FILE *f = fopen(path, "r");
		if (f) {
			out = heap_caps_malloc(64 * 1024 + 1, MALLOC_CAP_SPIRAM);
			if (out) {
				size_t n = fread(out, 1, 64 * 1024, f);
				out[n] = '\0';
			}
			fclose(f);
		}
	}
	free(nums);
	return out;
}

/* ---------- test ---------- */

static portMUX_TYPE s_test_lock = portMUX_INITIALIZER_UNLOCKED;

static void test_task(void *arg)
{
	const char *kind = arg;
	vTaskDelay(pdMS_TO_TICKS(500)); /* let the web answer go out */
	ESP_LOGW(TAG, "test crash: %s", kind);
	vTaskDelay(pdMS_TO_TICKS(100));
	if (strcmp(kind, "spin") == 0) {
		portENTER_CRITICAL(&s_test_lock); /* ticks stop on this core: the interrupt watchdog panics */
		while (true) {
		}
	} else if (strcmp(kind, "hang") == 0) {
		__asm__ volatile("csrci mstatus, 8"); /* no interrupts at all: only the hardware watchdog can reset */
		while (true) {
		}
	}
	abort();
}

void crash_test(const char *kind)
{
	static char k[8];
	strlcpy(k, kind, sizeof k);
	/* core 0 has the interrupt watchdog's interrupt, so "hang" there blocks it too */
	xTaskCreatePinnedToCore(test_task, "crash_test", 3072, k, 20, NULL, 0);
}
