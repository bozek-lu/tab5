#include "song.h"

#include <stdlib.h>
#include <string.h>

#include "esp_heap_caps.h"

#define MAX_NOTES  20000
#define MAX_TEMPOS 512

typedef struct {
	uint32_t start, end; /* ticks; end 0 while the note is down */
	uint8_t note, ch, track;
} raw_t;

typedef struct {
	uint32_t tick, uspq; /* microseconds per quarter note */
} tempo_t;

typedef struct {
	const uint8_t *p, *end;
} reader_t;

static uint32_t be(const uint8_t *p, int bytes)
{
	uint32_t v = 0;
	while (bytes--) {
		v = v << 8 | *p++;
	}
	return v;
}

static int byte(reader_t *r)
{
	return r->p < r->end ? *r->p++ : 0;
}

static uint32_t varlen(reader_t *r)
{
	uint32_t v = 0;
	for (int i = 0; i < 4; i++) {
		int b = byte(r);
		v = v << 7 | (b & 0x7F);
		if (b < 0x80) {
			break;
		}
	}
	return v;
}

static void skip(reader_t *r, uint32_t n)
{
	r->p = n < (uint32_t)(r->end - r->p) ? r->p + n : r->end;
}

static void read_track(reader_t r, int track, raw_t *raw, int *n, tempo_t *tempos, int *n_tempos)
{
	uint32_t tick = 0;
	int status = 0, first = *n;
	while (r.p < r.end) {
		tick += varlen(&r);
		if (r.p >= r.end) {
			break;
		}
		int s = *r.p;
		if (s & 0x80) {
			r.p++;
		} else if (status) {
			s = status;
		} else {
			break; /* data without a status: broken track */
		}
		if (s == 0xFF) {
			int type = byte(&r);
			uint32_t len = varlen(&r);
			if (type == 0x2F) {
				break;
			}
			if (type == 0x51 && len == 3 && r.end - r.p >= 3 && *n_tempos < MAX_TEMPOS) {
				tempos[(*n_tempos)++] = (tempo_t){tick, be(r.p, 3)};
			}
			skip(&r, len);
		} else if (s >= 0xF0) {
			skip(&r, varlen(&r));
		} else {
			status = s;
			int kind = s & 0xF0, ch = s & 0x0F;
			int a = byte(&r) & 127, b = kind == 0xC0 || kind == 0xD0 ? 0 : byte(&r);
			if ((kind != 0x90 && kind != 0x80) || ch == 9) {
				continue;
			}
			if (kind == 0x90 && b > 0) {
				if (*n < MAX_NOTES) {
					raw[(*n)++] = (raw_t){tick, 0, a, ch, track};
				}
				continue;
			}
			for (int i = first; i < *n; i++) { /* ends the oldest one still down */
				if (raw[i].note == a && raw[i].ch == ch && !raw[i].end) {
					raw[i].end = tick > raw[i].start ? tick : raw[i].start + 1;
					break;
				}
			}
			while (first < *n && raw[first].end) {
				first++; /* keeps the search short */
			}
		}
	}
	for (int i = first; i < *n; i++) {
		if (!raw[i].end) {
			raw[i].end = tick > raw[i].start ? tick : raw[i].start + 1;
		}
	}
}

static int by_tick(const void *a, const void *b)
{
	const tempo_t *x = a, *y = b;
	return (x->tick > y->tick) - (x->tick < y->tick);
}

static int by_time(const void *a, const void *b)
{
	const song_note_t *x = a, *y = b;
	if (x->t != y->t) {
		return x->t > y->t ? 1 : -1;
	}
	return x->note - y->note;
}

static uint32_t to_ms(uint32_t tick, const tempo_t *tempos, int n_tempos, int division)
{
	uint64_t us = 0;
	uint32_t at = 0, uspq = 500000;
	for (int i = 0; i < n_tempos && tempos[i].tick <= tick; i++) {
		us += (uint64_t)(tempos[i].tick - at) * uspq / division;
		at = tempos[i].tick;
		uspq = tempos[i].uspq;
	}
	return (uint32_t)((us + (uint64_t)(tick - at) * uspq / division) / 1000);
}

bool song_parse(const uint8_t *data, size_t size, song_t *out)
{
	memset(out, 0, sizeof *out);
	if (size < 22 || memcmp(data, "MThd", 4) != 0) {
		return false;
	}
	int tracks = be(data + 10, 2), division = be(data + 12, 2);
	if (division == 0 || division & 0x8000) {
		return false; /* SMPTE timing: not used for piano songs */
	}
	raw_t *raw = heap_caps_malloc(MAX_NOTES * sizeof *raw, MALLOC_CAP_SPIRAM);
	tempo_t *tempos = heap_caps_malloc(MAX_TEMPOS * sizeof *tempos, MALLOC_CAP_SPIRAM);
	int n = 0, n_tempos = 0;
	bool ok = raw && tempos;
	const uint8_t *p = data + 8 + be(data + 4, 4), *end = data + size;
	for (int t = 0; ok && t < tracks && p < end && end - p > 8;) {
		uint32_t len = be(p + 4, 4), room = (uint32_t)(end - p - 8);
		bool is_track = memcmp(p, "MTrk", 4) == 0;
		p += 8;
		len = len < room ? len : room;
		if (is_track) {
			read_track((reader_t){p, p + len}, t++, raw, &n, tempos, &n_tempos);
		}
		p += len;
	}
	out->notes = n ? heap_caps_malloc(n * sizeof *out->notes, MALLOC_CAP_SPIRAM) : NULL;
	if (out->notes) {
		qsort(tempos, n_tempos, sizeof *tempos, by_tick);
		uint32_t channels = 0;
		int track_a = raw[0].track, track_b = -1;
		bool two_tracks = true;
		for (int i = 0; i < n; i++) {
			channels |= 1u << raw[i].ch;
			if (raw[i].track != track_a && track_b < 0) {
				track_b = raw[i].track;
			}
			two_tracks &= raw[i].track == track_a || raw[i].track == track_b;
		}
		two_tracks &= track_b >= 0;
		for (int i = 0; i < n; i++) {
			const raw_t *r = &raw[i];
			bool right = channels == 3 ? r->ch == 0 : two_tracks ? r->track == track_a : r->note >= 60;
			int note = r->note;
			while (note < SONG_LOW) note += 12;
			while (note > SONG_HIGH) note -= 12;
			uint32_t t = to_ms(r->start, tempos, n_tempos, division), e = to_ms(r->end, tempos, n_tempos, division);
			out->notes[i] = (song_note_t){t, e - t < 50 ? 50 : e - t, note, right ? HAND_RIGHT : HAND_LEFT};
		}
		qsort(out->notes, n, sizeof *out->notes, by_time);
		/* the same key twice at once (after folding): keep one */
		int64_t last[128];
		for (int i = 0; i < 128; i++) {
			last[i] = -1000;
		}
		for (int i = 0; i < n; i++) {
			song_note_t x = out->notes[i];
			if (x.t - last[x.note] < 10) {
				continue;
			}
			last[x.note] = x.t;
			out->notes[out->n++] = x;
			out->duration = x.t + x.d > out->duration ? x.t + x.d : out->duration;
		}
	}
	free(raw);
	free(tempos);
	return out->n > 0;
}

void song_free(song_t *s)
{
	free(s->notes);
	memset(s, 0, sizeof *s);
}
