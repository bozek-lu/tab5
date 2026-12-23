#include "offline.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "bsp/m5stack_tab5.h"
#include "config.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "practice.h"
#include "sdcard.h"

static const char *TAG = "offline";

/* 8.3 names on purpose: no second (short) name that would get past the web server's check */
#define DATA_PATH  BSP_SD_MOUNT_POINT "/tab5/" OFFLINE_DATA_NAME "dat"
#define DATA_NEW   BSP_SD_MOUNT_POINT "/tab5/" OFFLINE_DATA_NAME "new"
#define SONGS_DIR  BSP_SD_MOUNT_POINT "/songs"
#define INDEX_PATH SONGS_DIR "/index.json" /* {"<file>": "<added|notes|seconds>"}: which version is on the card */
#define MAX_FILE   (2 * 1024 * 1024)
#define CLOCK_SET  1700000000 /* any earlier time means NTP has not answered yet */

static SemaphoreHandle_t s_lock; /* the index and the song files: written by the homepi task, read by the tutor's */
static cJSON *s_index;
static time_t s_saved_at;
static int s_saved_n; /* sources in the last save */

/* ---------- files ---------- */

static uint8_t *read_file(const char *path, size_t *size)
{
	struct stat st;
	if (stat(path, &st) != 0 || st.st_size <= 0 || st.st_size > MAX_FILE) {
		return NULL;
	}
	FILE *f = fopen(path, "rb");
	uint8_t *buf = f ? heap_caps_malloc(st.st_size + 1, MALLOC_CAP_SPIRAM) : NULL;
	bool ok = buf && fread(buf, 1, st.st_size, f) == (size_t)st.st_size;
	if (f) {
		fclose(f);
	}
	if (!ok) {
		free(buf);
		return NULL;
	}
	buf[st.st_size] = '\0';
	if (size) {
		*size = st.st_size;
	}
	return buf;
}

/* Written next to the old copy and swapped, so a power cut never leaves half a file under the real name */
static bool write_file(const char *path, const char *tmp, const void *data, size_t size)
{
	FILE *f = fopen(tmp, "wb");
	bool ok = f && fwrite(data, 1, size, f) == size;
	if (f) {
		ok &= fclose(f) == 0;
	}
	if (ok) {
		remove(path);
		ok = rename(tmp, path) == 0;
	}
	if (!ok) {
		ESP_LOGW(TAG, "could not write %s", path);
	}
	return ok;
}

static cJSON *read_json(const char *path)
{
	char *text = (char *)read_file(path, NULL);
	cJSON *j = text ? cJSON_Parse(text) : NULL;
	free(text);
	return j;
}

/* ---------- last known data ---------- */

/* Load changes every few seconds and traffic is a difference of two readings: old ones say nothing */
static bool worth_saving(int src)
{
	return src != SRC_QUICK && src != SRC_NET;
}

void offline_save(const homepi_docs_t *docs)
{
	time_t now = time(NULL);
	int n = 0;
	for (int i = 0; i < SRC_COUNT; i++) {
		n += docs->doc[i] && worth_saving(i);
	}
	/* a source that came in late (the forecast needs the clock set first) does not wait for its turn */
	bool early = s_saved_at && now - s_saved_at < OFFLINE_SAVE_SECONDS && n <= s_saved_n;
	if (!sdcard_mounted() || now < CLOCK_SET || early) {
		return;
	}
	bool news = false;
	cJSON *root = cJSON_CreateObject();
	for (int i = 0; root && i < SRC_COUNT; i++) {
		if (!docs->doc[i] || !worth_saving(i)) {
			continue;
		}
		news |= !docs->saved[i] && !docs->failed[i];
		cJSON *e = cJSON_AddObjectToObject(root, HOMEPI_SRC_NAME[i]);
		cJSON_AddNumberToObject(e, "at", (double)(docs->ok_at[i] < CLOCK_SET ? now : docs->ok_at[i]));
		cJSON_AddItemReferenceToObject(e, "doc", docs->doc[i]);
	}
	char *text = news ? cJSON_PrintUnformatted(root) : NULL;
	cJSON_Delete(root);
	if (!text) {
		return;
	}
	mkdir(BSP_SD_MOUNT_POINT "/tab5", 0775);
	size_t len = strlen(text);
	if (write_file(DATA_PATH, DATA_NEW, text, len) && !s_saved_at) {
		ESP_LOGI(TAG, "data saved to the card (%u bytes), again every %d min", (unsigned)len, OFFLINE_SAVE_SECONDS / 60);
	}
	s_saved_n = n;
	s_saved_at = now; /* also after a failure: a broken card is not tried every 30 s */
	cJSON_free(text);
}

void offline_start(cJSON *saved[SRC_COUNT], time_t at[SRC_COUNT])
{
	memset(saved, 0, SRC_COUNT * sizeof *saved);
	memset(at, 0, SRC_COUNT * sizeof *at);
	if (!s_lock) {
		s_lock = xSemaphoreCreateMutex();
	}
	if (!sdcard_mounted() || !s_lock) {
		return;
	}

	cJSON *root = read_json(DATA_PATH);
	if (!root) {
		root = read_json(DATA_NEW); /* the power went between removing the old copy and renaming the new one */
	}
	int n = 0;
	for (int i = 0; i < SRC_COUNT; i++) {
		cJSON *e = cJSON_GetObjectItemCaseSensitive(root, HOMEPI_SRC_NAME[i]);
		const cJSON *when = cJSON_GetObjectItemCaseSensitive(e, "at");
		if (worth_saving(i) && cJSON_IsNumber(when)) {
			saved[i] = cJSON_DetachItemFromObjectCaseSensitive(e, "doc");
			at[i] = (time_t)when->valuedouble;
			n += saved[i] != NULL;
		}
	}
	cJSON_Delete(root);

	mkdir(SONGS_DIR, 0775);
	cJSON *index = read_json(INDEX_PATH);
	if (!cJSON_IsObject(index)) {
		cJSON_Delete(index);
		index = cJSON_CreateObject();
	}
	/* a file someone took off the card is fetched again */
	for (cJSON *it = index ? index->child : NULL, *next; it; it = next) {
		next = it->next;
		char path[200];
		struct stat st;
		snprintf(path, sizeof path, SONGS_DIR "/%s", it->string);
		if (stat(path, &st) != 0) {
			cJSON_Delete(cJSON_DetachItemViaPointer(index, it));
		}
	}
	xSemaphoreTake(s_lock, portMAX_DELAY);
	s_index = index;
	xSemaphoreGive(s_lock);
	ESP_LOGI(TAG, "from the card: %d of the dashboard's sources, %d songs", n, cJSON_GetArraySize(index));
}

/* ---------- songs ---------- */

/* Names come from the network: only plain ones become a path */
static bool good_name(const char *s)
{
	size_t n = strlen(s);
	if (n == 0 || n > 120 || s[0] == '.' || strcasecmp(s, "index.json") == 0) {
		return false;
	}
	for (; *s; s++) {
		bool plain = (*s >= '0' && *s <= '9') || ((*s | 32) >= 'a' && (*s | 32) <= 'z') || strchr("-_.", *s);
		if (!plain) {
			return false;
		}
	}
	return true;
}

/* A song transcribed again keeps its file name; these change */
static void version_of(const cJSON *song, char *out, size_t size)
{
	snprintf(out, size, "%s|%.0f|%.0f", jstr(song, "added"), jnum(song, "notes", 0), jnum(song, "seconds", 0));
}

static void index_save(void) /* with the lock held */
{
	char *text = cJSON_PrintUnformatted(s_index);
	if (text) {
		write_file(INDEX_PATH, SONGS_DIR "/index.new", text, strlen(text));
		cJSON_free(text);
	}
}

static void drop_song(cJSON *entry) /* with the lock held */
{
	char path[200];
	snprintf(path, sizeof path, SONGS_DIR "/%s", entry->string);
	remove(path);
	cJSON_Delete(cJSON_DetachItemViaPointer(s_index, entry));
}

void offline_sync_songs(const cJSON *songs)
{
	if (!sdcard_mounted() || !s_index || cJSON_GetArraySize(songs) == 0) {
		return; /* an empty list is more likely a fault on the Pi than a wish to lose every song */
	}
	/* Songs that are gone or changed first: an outdated copy must not be played */
	int dropped = 0, added = 0;
	xSemaphoreTake(s_lock, portMAX_DELAY);
	for (cJSON *it = s_index->child, *next; it; it = next) {
		next = it->next;
		const cJSON *song, *found = NULL;
		cJSON_ArrayForEach(song, songs)
		{
			if (strcmp(jstr(song, "file"), it->string) == 0) {
				found = song;
				break;
			}
		}
		char version[80];
		version_of(found, version, sizeof version);
		if (!found || !cJSON_IsString(it) || strcmp(version, it->valuestring) != 0) {
			drop_song(it);
			dropped++;
		}
	}
	if (dropped) {
		index_save();
	}
	xSemaphoreGive(s_lock);

	const cJSON *song;
	cJSON_ArrayForEach(song, songs)
	{
		const char *file = jstr(song, "file");
		if (!good_name(file) || cJSON_GetObjectItemCaseSensitive(s_index, file)) {
			continue;
		}
		if (practice_active()) {
			break; /* memory and Wi-Fi belong to the piano; the rest comes afterwards */
		}
		size_t size = 0;
		uint8_t *data = homepi_song(file, &size);
		if (!data) {
			break; /* the next refresh tries again */
		}
		char path[200], version[80];
		snprintf(path, sizeof path, SONGS_DIR "/%s", file);
		version_of(song, version, sizeof version);
		xSemaphoreTake(s_lock, portMAX_DELAY);
		bool ok = write_file(path, SONGS_DIR "/song.new", data, size);
		if (ok) {
			cJSON_AddStringToObject(s_index, file, version);
			index_save();
			added++;
		}
		xSemaphoreGive(s_lock);
		free(data);
		if (!ok) {
			break;
		}
	}
	if (added || dropped) {
		ESP_LOGI(TAG, "songs on the card: %d new, %d removed or outdated, %d in all", added, dropped, offline_song_count());
	}
}

uint8_t *offline_song(const char *file, size_t *size)
{
	if (!sdcard_mounted() || !s_lock) {
		return NULL;
	}
	uint8_t *data = NULL;
	xSemaphoreTake(s_lock, portMAX_DELAY);
	if (s_index && good_name(file) && cJSON_GetObjectItemCaseSensitive(s_index, file)) {
		char path[200];
		snprintf(path, sizeof path, SONGS_DIR "/%s", file);
		data = read_file(path, size);
	}
	xSemaphoreGive(s_lock);
	return data;
}

int offline_song_count(void)
{
	if (!s_lock) {
		return 0;
	}
	xSemaphoreTake(s_lock, portMAX_DELAY);
	int n = cJSON_GetArraySize(s_index);
	xSemaphoreGive(s_lock);
	return n;
}
