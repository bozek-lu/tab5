/*
 * Crash reports: what the Tab5 was doing when it crashed or a watchdog restarted it.
 *
 * The last log lines, the panic output (registers and backtrace) and a few numbers (uptime, free memory) are
 * kept in LP memory (RTC_NOINIT), which keeps its contents through every restart except a power-on and is
 * not behind a cache, so even a hardware watchdog reset leaves it intact. The next start turns them into a
 * report: /sdcard/tab5/crashes/<event seq>.txt, served at GET /crash (the newest) and /sd/tab5/crashes/.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* First thing in app_main, before remote_log_init(): takes what the previous start left behind */
void crash_init(void);
/* Called for every log line (remote.c's log hook) */
void crash_log(const char *text, size_t len);
/* True when the previous start ended in a crash or a watchdog reset */
bool crash_happened(void);
/* Words for the start event, e.g. "hardware watchdog (CORE_MWDT) after 2 h 5 min up, 3rd quick restart in a row" */
const char *crash_summary(void);
/* The event number of the crash event, so the report file carries the same number */
void crash_set_event(uint32_t seq);
/* Once the SD card is mounted: writes the report (if any) and keeps the newest 30 */
void crash_sd_ready(void);
/* The newest report as text (malloc'd, free() it), or NULL when there is none */
char *crash_latest_report(void);
/* Test: kind "panic" (abort), "spin" (stuck in a critical section: interrupt watchdog) or "hang" (interrupts off:
 * hardware watchdog), about half a second later so the web answer still goes out. */
void crash_test(const char *kind);
