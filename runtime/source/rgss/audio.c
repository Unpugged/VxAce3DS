/*
 * Audio: RGSS3's BGM, BGS, ME and SE through the DSP (ndsp).
 *
 * Channels: 0 BGM, 1 BGS, 2 ME, 3..15 SE, 16 movie sound, 17..19 long SEs.
 * BGM, BGS, ME, movie sound and SEs over 5 s are streamed: a thread decodes ahead into a ring of wave buffers.
 * Other SEs are decoded whole into a small cache in linear memory and played from there.
 * Ogg Vorbis (with RPG Maker's LOOPSTART / LOOPLENGTH tags), MP3 and PCM WAV are supported.
 */
#ifdef HAVE_MRUBY

#include <3ds.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define STB_VORBIS_HEADER_ONLY
#define STB_VORBIS_NO_PUSHDATA_API
#include "stb_vorbis.c"
#include "minimp3.h"

#include "log.h"
#include "rgss/graphics.h"
#include "rgss/audio.h"
#include "rgss/binding.h"
#include "rgss/files.h"

#define CH_BGM 0
#define CH_BGS 1
#define CH_ME 2
#define CH_SE_FIRST 3
#define CH_SE_COUNT 13
#define CH_MOVIE 16
#define CH_LONG_SE 17
#define LONG_SES 3

#define NBUF 4
#define BUF_FRAMES 4096
#define SE_CACHE_BYTES (2u * 1024 * 1024)
#define SE_MAX_FRAMES 220500u   /* 5 s at 44.1 kHz; longer ones are streamed */

static const char* const audio_exts[] = { ".ogg", ".wav", ".mp3", ".mid", ".midi", NULL };

/* ------------------------------------------------------------------------------------------ */
/* Decoders: interleaved stereo s16 out, whatever the source.                                  */

typedef struct
{
	mp3dec_t dec;
	long start, size;        /* where the sound starts in the file (after the tags), and its length from there */
	double frame_bytes;      /* average size of an MP3 frame */
	int frame_samples;
	u8 in[16 * 1024];
	int in_pos, in_len;
	s16 pcm[MINIMP3_MAX_SAMPLES_PER_FRAME];
	int pcm_pos, pcm_len;    /* in sample pairs */
} Mp3;

typedef struct
{
	stb_vorbis* vb;      /* Ogg */
	Mp3* mp3;            /* MP3, read from f */
	FILE* f;             /* WAV, MP3 */
	long data_off;
	u32 data_frames;
	int bits, channels, align;
	int rate;
	u32 total;           /* frames; 0 if unknown */
	u32 pos;
	u32 loop_start, loop_end;
} Decoder;

static void dec_close(Decoder* d)
{
	if (d->vb) stb_vorbis_close(d->vb);   /* closes the file too */
	if (d->f) fclose(d->f);
	free(d->mp3);
	memset(d, 0, sizeof(*d));
}

static u32 rd_u32(const u8* p) { return p[0] | p[1] << 8 | p[2] << 16 | (u32)p[3] << 24; }
static u16 rd_u16(const u8* p) { return p[0] | p[1] << 8; }

static bool wav_open(Decoder* d, FILE* f)
{
	u8 h[12];
	if (fread(h, 1, 12, f) != 12 || memcmp(h + 8, "WAVE", 4)) return false;
	bool have_fmt = false;
	int format = 0;
	for (;;)
	{
		u8 c[8];
		if (fread(c, 1, 8, f) != 8) return false;
		u32 size = rd_u32(c + 4);
		if (!memcmp(c, "fmt ", 4))
		{
			u8 fm[16];
			if (size < 16 || fread(fm, 1, 16, f) != 16) return false;
			format = rd_u16(fm);
			d->channels = rd_u16(fm + 2);
			d->rate = (int)rd_u32(fm + 4);
			d->align = rd_u16(fm + 12);
			d->bits = rd_u16(fm + 14);
			have_fmt = true;
			if (fseek(f, (long)(size - 16 + (size & 1)), SEEK_CUR)) return false;
		}
		else if (!memcmp(c, "data", 4))
		{
			if (!have_fmt) return false;
			if (format != 1 && format != 0xFFFE) return false;
			if (d->channels < 1 || d->channels > 2 || (d->bits != 8 && d->bits != 16 && d->bits != 24 && d->bits != 32)) return false;
			if (format == 0xFFFE && d->bits == 32) return false;   /* could be float */
			if (d->align != d->channels * d->bits / 8 || d->rate <= 0) return false;
			d->data_off = ftell(f);
			d->data_frames = size / d->align;
			d->total = d->data_frames;
			d->f = f;
			return true;
		}
		else if (fseek(f, (long)(size + (size & 1)), SEEK_CUR)) return false;
	}
}

/* Decodes the next MP3 frame into m->pcm. False at the end of the data. */
static bool mp3_next(FILE* f, Mp3* m, mp3dec_frame_info_t* info)
{
	for (;;)
	{
		int left = m->in_len - m->in_pos;
		if (left < 4 * 1024)
		{
			memmove(m->in, m->in + m->in_pos, (size_t)left);
			left += (int)fread(m->in + left, 1, sizeof(m->in) - (size_t)left, f);
			m->in_pos = 0;
			m->in_len = left;
		}
		if (left < 16) return false;
		int n = mp3dec_decode_frame(&m->dec, m->in + m->in_pos, left, m->pcm, info);
		if (info->frame_bytes == 0) m->in_pos = m->in_len;   /* nothing that looks like a frame */
		else m->in_pos += info->frame_bytes;
		if (n <= 0) continue;
		m->pcm_pos = 0;
		m->pcm_len = n;
		if (info->channels == 1)
			for (int i = n - 1; i >= 0; i--) m->pcm[i * 2] = m->pcm[i * 2 + 1] = m->pcm[i];
		return true;
	}
}

static void mp3_rewind(Decoder* d, long offset)
{
	Mp3* m = d->mp3;
	fseek(d->f, m->start + offset, SEEK_SET);
	mp3dec_init(&m->dec);
	m->in_pos = m->in_len = m->pcm_pos = m->pcm_len = 0;
}

/* Number of frames, when the first one is a "Xing" or "Info" frame that tells. */
static u32 mp3_xing_frames(const u8* frame, int size)
{
	for (int i = 4; i + 12 <= size && i < 64; i++)
		if ((!memcmp(frame + i, "Xing", 4) || !memcmp(frame + i, "Info", 4)) && (frame[i + 7] & 1))
			return (u32)frame[i + 8] << 24 | frame[i + 9] << 16 | frame[i + 10] << 8 | frame[i + 11];
	return 0;
}

static bool mp3_open(Decoder* d, FILE* f)
{
	u8 h[10];
	Mp3* m = calloc(1, sizeof(Mp3));
	if (!m || fread(h, 1, 10, f) != 10) { free(m); return false; }
	d->f = f;
	d->mp3 = m;
	if (!memcmp(h, "ID3", 3))
		m->start = 10 + ((h[6] & 127) << 21 | (h[7] & 127) << 14 | (h[8] & 127) << 7 | (h[9] & 127));
	fseek(f, 0, SEEK_END);
	m->size = ftell(f) - m->start;
	mp3_rewind(d, 0);

	mp3dec_frame_info_t info;
	u32 frames = 0;
	bool ok = mp3_next(f, m, &info);
	if (ok)
	{
		int first = m->in_pos - info.frame_bytes + info.frame_offset;
		frames = mp3_xing_frames(m->in + first, info.frame_bytes - info.frame_offset);
		if (frames)   /* that frame is only information, not sound */
		{
			m->start += first + info.frame_bytes - info.frame_offset;
			m->size -= first + info.frame_bytes - info.frame_offset;
		}
		d->rate = info.hz;
		d->channels = info.channels;
		m->frame_samples = m->pcm_len;
		m->frame_bytes = frames ? (double)m->size / frames : info.bitrate_kbps * 125.0 * m->pcm_len / info.hz;
		if (!frames && m->size < 256 * 1024)   /* short sounds are decoded whole, so count what's there */
		{
			frames = 1;
			while (mp3_next(f, m, &info)) frames++;
		}
	}
	if (!ok || m->frame_bytes < 1)
	{
		d->f = NULL;
		d->mp3 = NULL;
		free(m);
		return false;
	}
	d->total = frames * (u32)m->frame_samples;   /* 0: unknown, so it plays until the data ends */
	mp3_rewind(d, 0);
	return true;
}

static u32 parse_u32(const char* s)
{
	return (u32)strtoul(s, NULL, 10);
}

static void ogg_loop_tags(Decoder* d)
{
	stb_vorbis_comment c = stb_vorbis_get_comment(d->vb);
	bool have_start = false, have_len = false, have_end = false;
	u32 start = 0, len = 0, end = 0;
	for (int i = 0; i < c.comment_list_length; i++)
	{
		const char* s = c.comment_list[i];
		if (!strncasecmp(s, "LOOPSTART=", 10)) { start = parse_u32(s + 10); have_start = true; }
		else if (!strncasecmp(s, "LOOPLENGTH=", 11)) { len = parse_u32(s + 11); have_len = true; }
		else if (!strncasecmp(s, "LOOPEND=", 8)) { end = parse_u32(s + 8); have_end = true; }
	}
	if (!have_start) return;
	u32 e = have_len ? start + len : have_end ? end : d->total;
	if (e > d->total || e == 0) e = d->total;
	if (start < e)
	{
		d->loop_start = start;
		d->loop_end = e;
	}
}

static bool dec_open_new(Decoder* d, const char* path);

/* Opens a file found by rgss_find_file. Games may ask for the same music every few frames, so a file that can't
 * be read is only tried once. */
static bool dec_open(Decoder* d, const char* path)
{
	static u32 bad[16];
	static unsigned nbad;
	u32 hash = 2166136261u;
	for (const char* c = path; *c; c++) hash = (hash ^ (u8)*c) * 16777619u;
	memset(d, 0, sizeof(*d));
	for (unsigned i = 0; i < nbad && i < 16; i++)
		if (bad[i] == hash) return false;
	if (dec_open_new(d, path)) return true;
	bad[nbad++ % 16] = hash;
	return false;
}

static bool dec_open_new(Decoder* d, const char* path)
{
	FILE* f = fopen(path, "rb");
	if (!f) return false;
	setvbuf(f, NULL, _IOFBF, 32 * 1024);
	char magic[4];
	if (fread(magic, 1, 4, f) != 4) { fclose(f); return false; }
	rewind(f);
	if (!memcmp(magic, "OggS", 4))
	{
		int err = 0;
		d->vb = stb_vorbis_open_file(f, 1, &err, NULL);
		if (!d->vb) { fclose(f); log_printf("Audio: %s isn't readable Vorbis (%d)\n", path, err); return false; }
		stb_vorbis_info info = stb_vorbis_get_info(d->vb);
		if (info.channels < 1 || info.channels > 2)
		{
			log_printf("Audio: %s has %d channels; only mono and stereo play\n", path, info.channels);
			dec_close(d);
			return false;
		}
		d->rate = (int)info.sample_rate;
		d->channels = info.channels;
		d->total = stb_vorbis_stream_length_in_samples(d->vb);
		d->loop_end = d->total;
		ogg_loop_tags(d);
		return true;
	}
	if (!memcmp(magic, "RIFF", 4))
	{
		if (wav_open(d, f))
		{
			d->loop_end = d->total;
			fseek(f, d->data_off, SEEK_SET);
			return true;
		}
		fclose(f);
		log_printf("Audio: %s is a WAV format that isn't supported (PCM only)\n", path);
		return false;
	}
	if (!memcmp(magic, "ID3", 3) || ((u8)magic[0] == 0xFF && ((u8)magic[1] & 0xE0) == 0xE0))
	{
		if (mp3_open(d, f))
		{
			d->loop_end = d->total;
			return true;
		}
		fclose(f);
		log_printf("Audio: %s isn't readable MP3\n", path);
		return false;
	}
	fclose(f);
	if (!memcmp(magic, "MThd", 4))
		rgss_warn_once("Audio: MIDI isn't supported (convert to Ogg)");
	else
		log_printf("Audio: %s is in an unknown format\n", path);
	return false;
}

static bool dec_seek(Decoder* d, u32 frame)
{
	if (d->total && frame > d->total) frame = d->total;
	if (d->vb)
	{
		if (!stb_vorbis_seek(d->vb, frame)) return false;
	}
	else if (d->mp3)
	{
		/* To the frame, by its average size, then to the sample inside it. */
		Mp3* m = d->mp3;
		u32 n = frame / (u32)m->frame_samples;
		mp3dec_frame_info_t info;
		mp3_rewind(d, (long)(n * m->frame_bytes));
		if (mp3_next(d->f, m, &info)) m->pcm_pos = frame % m->frame_samples < (u32)m->pcm_len ? (int)(frame % m->frame_samples) : 0;
	}
	else if (d->f)
	{
		if (fseek(d->f, d->data_off + (long)frame * d->align, SEEK_SET)) return false;
	}
	d->pos = frame;
	return true;
}

/* Up to n frames into out (2n shorts). 0 at the end of the data. */
static u32 dec_read(Decoder* d, s16* out, u32 n)
{
	u32 got = 0;
	if (d->vb)
	{
		while (got < n)
		{
			int r = stb_vorbis_get_samples_short_interleaved(d->vb, 2, out + got * 2, (int)(n - got) * 2);
			if (r <= 0) break;
			got += (u32)r;
		}
	}
	else if (d->mp3)
	{
		Mp3* m = d->mp3;
		mp3dec_frame_info_t info;
		while (got < n)
		{
			if (m->pcm_pos >= m->pcm_len && !mp3_next(d->f, m, &info)) break;
			u32 chunk = (u32)(m->pcm_len - m->pcm_pos);
			if (chunk > n - got) chunk = n - got;
			memcpy(out + got * 2, m->pcm + m->pcm_pos * 2, chunk * 4);
			m->pcm_pos += (int)chunk;
			got += chunk;
		}
	}
	else if (d->f)
	{
		if (d->pos >= d->data_frames) return 0;
		if (n > d->data_frames - d->pos) n = d->data_frames - d->pos;
		u8 tmp[4096];
		while (got < n)
		{
			u32 chunk = n - got;
			if (chunk > sizeof(tmp) / (u32)d->align) chunk = sizeof(tmp) / (u32)d->align;
			u32 r = (u32)fread(tmp, (size_t)d->align, chunk, d->f);
			if (r == 0) break;
			s16* o = out + got * 2;
			for (u32 i = 0; i < r; i++)
			{
				s16 l, rr;
				if (d->bits >= 16)   /* the top 16 bits of each sample */
				{
					const u8* s = tmp + i * d->align + d->bits / 8 - 2;
					l = (s16)rd_u16(s);
					rr = d->channels == 2 ? (s16)rd_u16(s + d->bits / 8) : l;
				}
				else
				{
					l = (s16)((tmp[i * d->align] - 128) << 8);
					rr = d->channels == 2 ? (s16)((tmp[i * d->align + 1] - 128) << 8) : l;
				}
				o[i * 2] = l;
				o[i * 2 + 1] = rr;
			}
			got += r;
			if (r < chunk) break;
		}
	}
	d->pos += got;
	return got;
}

/* ------------------------------------------------------------------------------------------ */
/* Streams                                                                                     */

typedef struct
{
	int chn;
	bool active;
	Decoder dec;
	ndspWaveBuf wb[NBUF];
	s16* data[NBUF];
	u32 wbstart[NBUF];
	int next;              /* ring index of the next buffer to refill */
	bool loop, eof, paused;
	float vol, pitch;      /* 0..1, 1.0 = normal */
	float fade_mul, fade_from, fade_to;
	u64 fade_start;
	u32 fade_len;
	bool fading, fade_stop;
	char name[256];
} Stream;

enum { S_BGM, S_BGS, S_ME, S_MOVIE, S_SE, S_COUNT = S_SE + LONG_SES };

static Stream g_streams[S_COUNT];
static bool g_ok;
static LightLock g_lock;
static Thread g_thread;
static volatile bool g_running;
static bool g_bgm_held;    /* BGM paused while an ME plays */

static void chn_setup(int chn, int rate, float pitch, float vol)
{
	ndspChnReset(chn);
	ndspChnSetInterp(chn, NDSP_INTERP_LINEAR);
	ndspChnSetFormat(chn, NDSP_FORMAT_STEREO_PCM16);
	ndspChnSetRate(chn, (float)rate * pitch);
	float mix[12] = { 0 };
	mix[0] = mix[1] = vol;
	ndspChnSetMix(chn, mix);
}

static void stream_apply_vol(Stream* s)
{
	float mix[12] = { 0 };
	mix[0] = mix[1] = s->vol * s->fade_mul;
	ndspChnSetMix(s->chn, mix);
}

static void stream_stop(Stream* s)
{
	if (!s->active) return;
	ndspChnWaveBufClear(s->chn);
	for (int i = 0; i < NBUF; i++) s->wb[i].status = NDSP_WBUF_FREE;
	dec_close(&s->dec);
	s->active = false;
	s->fading = false;
	s->name[0] = 0;
}

/* Decodes into one wave buffer and queues it. False at the end of a non-looping sound. */
static bool stream_fill_one(Stream* s, int i)
{
	Decoder* d = &s->dec;
	bool loops = s->loop && d->loop_end > d->loop_start;
	if (loops && d->pos >= d->loop_end) dec_seek(d, d->loop_start);
	u32 limit = BUF_FRAMES;
	if (loops && d->pos < d->loop_end && d->loop_end - d->pos < limit) limit = d->loop_end - d->pos;
	u32 start = d->pos;
	u32 n = dec_read(d, s->data[i], limit);
	if (n == 0 && s->loop && start != d->loop_start)
	{
		/* Total length was off, or the loop end lies past the data: wrap now. */
		dec_seek(d, d->loop_start);
		start = d->pos;
		limit = BUF_FRAMES;
		if (loops && d->loop_end - d->pos < limit) limit = d->loop_end - d->pos;
		n = dec_read(d, s->data[i], limit);
	}
	if (n == 0) return false;
	ndspWaveBuf* wb = &s->wb[i];
	memset(wb, 0, sizeof(*wb));
	wb->data_pcm16 = s->data[i];
	wb->nsamples = n;
	DSP_FlushDataCache(s->data[i], n * 4);
	s->wbstart[i] = start;
	ndspChnWaveBufAdd(s->chn, wb);
	return true;
}

static void stream_fill(Stream* s)
{
	while (!s->eof)
	{
		ndspWaveBuf* wb = &s->wb[s->next];
		if (wb->status != NDSP_WBUF_FREE && wb->status != NDSP_WBUF_DONE) break;
		if (!stream_fill_one(s, s->next)) { s->eof = true; break; }
		s->next = (s->next + 1) % NBUF;
	}
}

static bool stream_busy(Stream* s)
{
	for (int i = 0; i < NBUF; i++)
		if (s->wb[i].status == NDSP_WBUF_QUEUED || s->wb[i].status == NDSP_WBUF_PLAYING) return true;
	return false;
}

static u32 stream_pos(Stream* s)
{
	if (!s->active) return 0;
	u16 seq = ndspChnGetWaveBufSeq(s->chn);
	for (int i = 0; i < NBUF; i++)
		if (s->wb[i].status == NDSP_WBUF_PLAYING && s->wb[i].sequence_id == seq)
			return s->wbstart[i] + ndspChnGetSamplePos(s->chn);
	for (int i = 0; i < NBUF; i++)   /* nothing playing yet (paused or just queued) */
		if (s->wb[i].status == NDSP_WBUF_QUEUED) return s->wbstart[i];
	return s->dec.pos;
}

static void stream_fade(Stream* s, float from, float to, u32 ms, bool stop_at_end)
{
	s->fade_from = from;
	s->fade_to = to;
	s->fade_mul = from;
	s->fade_start = osGetTime();
	s->fade_len = ms ? ms : 1;
	s->fading = true;
	s->fade_stop = stop_at_end;
	stream_apply_vol(s);
}

static void bgm_release(void)
{
	if (!g_bgm_held) return;
	g_bgm_held = false;
	Stream* b = &g_streams[S_BGM];
	if (!b->active) return;
	b->paused = false;
	ndspChnSetPaused(b->chn, false);
	stream_fade(b, 0.0f, 1.0f, 1000, false);
}

/* Fades, refills and end of sound. Called with the lock held. */
static void stream_service(Stream* s, int which)
{
	if (!s->active) return;
	if (s->fading)
	{
		u64 t = osGetTime() - s->fade_start;
		if (t >= s->fade_len)
		{
			s->fading = false;
			s->fade_mul = s->fade_to;
			if (s->fade_stop)
			{
				stream_stop(s);
				if (which == S_ME) bgm_release();
				return;
			}
		}
		else s->fade_mul = s->fade_from + (s->fade_to - s->fade_from) * ((float)t / (float)s->fade_len);
		stream_apply_vol(s);
	}
	stream_fill(s);
	if (s->eof && !stream_busy(s))
	{
		stream_stop(s);
		if (which == S_ME) bgm_release();
	}
}

static void audio_thread(void* arg)
{
	(void)arg;
	while (g_running)
	{
		LightLock_Lock(&g_lock);
		for (int i = 0; i < S_COUNT; i++) stream_service(&g_streams[i], i);
		LightLock_Unlock(&g_lock);
		svcSleepThread(8 * 1000 * 1000LL);
	}
}

/* Starts a stream from an opened decoder (taken over). Lock held. */
static void stream_start(Stream* s, Decoder* d, const char* name, float vol, float pitch, u32 pos, bool loop, bool paused)
{
	stream_stop(s);
	s->dec = *d;
	s->active = true;
	s->loop = loop;
	s->eof = false;
	s->paused = paused;
	s->vol = vol;
	s->pitch = pitch;
	s->fade_mul = 1.0f;
	s->fading = false;
	s->next = 0;
	snprintf(s->name, sizeof(s->name), "%s", name);
	for (int i = 0; i < NBUF; i++) s->wb[i].status = NDSP_WBUF_FREE;
	chn_setup(s->chn, s->dec.rate, pitch, vol);
	ndspChnSetPaused(s->chn, paused);
	if (pos) dec_seek(&s->dec, pos);
	stream_fill(s);
}

/* ------------------------------------------------------------------------------------------ */
/* Sound effects                                                                               */

typedef struct SeEntry
{
	struct SeEntry* next;
	char name[256];
	s16* data;
	u32 frames;
	int rate;
	u32 bytes;
	u64 last_use;
} SeEntry;

static SeEntry* g_se_cache;
static u32 g_se_bytes;
static ndspWaveBuf g_se_wb[CH_SE_COUNT];
static u64 g_se_started[CH_SE_COUNT];

static bool se_in_use(const SeEntry* e)
{
	for (int i = 0; i < CH_SE_COUNT; i++)
		if (g_se_wb[i].data_pcm16 == e->data &&
			(g_se_wb[i].status == NDSP_WBUF_QUEUED || g_se_wb[i].status == NDSP_WBUF_PLAYING))
			return true;
	return false;
}

/* Frees the least recently used idle entry. False if none can go. */
static bool se_evict_one(void)
{
	SeEntry **victim = NULL;
	for (SeEntry** p = &g_se_cache; *p; p = &(*p)->next)
		if (!se_in_use(*p) && (!victim || (*p)->last_use < (*victim)->last_use)) victim = p;
	if (!victim) return false;
	SeEntry* e = *victim;
	*victim = e->next;
	g_se_bytes -= e->bytes;
	linearFree(e->data);
	free(e);
	return true;
}

/* Finds or loads an SE. A long one isn't loaded: its decoder is left open in d (and NULL returned). */
static SeEntry* se_load(const char* name, Decoder* d)
{
	for (SeEntry* e = g_se_cache; e; e = e->next)
		if (!strcmp(e->name, name)) return e;

	char path[256];
	if (!rgss_find_file(name, audio_exts, path, sizeof(path)))
	{
		log_printf("Audio: SE %s not found\n", name);
		return NULL;
	}
	if (!dec_open(d, path)) return NULL;
	u32 frames = d->total;
	if (frames == 0 || frames > SE_MAX_FRAMES) return NULL;
	u32 bytes = frames * 4;
	while (g_se_bytes + bytes > SE_CACHE_BYTES && se_evict_one()) {}
	s16* data = linearAlloc(bytes);
	while (!data && se_evict_one()) data = linearAlloc(bytes);
	while (!data && bitmap_free_linear(bytes)) data = linearAlloc(bytes);   /* textures come back when drawn */
	if (!data)
	{
		log_printf("Audio: no memory for SE %s\n", name);
		dec_close(d);
		return NULL;
	}
	u32 got = 0;
	while (got < frames)
	{
		u32 r = dec_read(d, data + got * 2, frames - got);
		if (r == 0) break;
		got += r;
	}
	int rate = d->rate;
	dec_close(d);
	if (got == 0)
	{
		linearFree(data);
		return NULL;
	}
	DSP_FlushDataCache(data, got * 4);
	SeEntry* e = calloc(1, sizeof(SeEntry));
	if (!e) { linearFree(data); return NULL; }
	snprintf(e->name, sizeof(e->name), "%s", name);
	e->data = data;
	e->frames = got;
	e->rate = rate;
	e->bytes = bytes;
	e->next = g_se_cache;
	g_se_cache = e;
	g_se_bytes += bytes;
	return e;
}

static void se_play(const char* name, float vol, float pitch)
{
	Decoder d = { 0 };
	SeEntry* e = se_load(name, &d);
	if (!e && d.rate)
	{
		/* Long: on the free stream, or the one that has played the longest. */
		static u64 started[LONG_SES];
		LightLock_Lock(&g_lock);
		int use = 0;
		for (int i = LONG_SES - 1; i >= 0; i--)
			if (!g_streams[S_SE + i].active) use = i;
		if (g_streams[S_SE + use].active)
			for (int i = 0; i < LONG_SES; i++)
				if (started[i] < started[use]) use = i;
		started[use] = osGetTime();
		stream_start(&g_streams[S_SE + use], &d, name, vol, pitch, 0, false, false);
		LightLock_Unlock(&g_lock);
	}
	if (!e) return;
	u64 now = osGetTime();
	e->last_use = now;
	int slot = -1;
	for (int i = 0; i < CH_SE_COUNT; i++)
		if (g_se_wb[i].status != NDSP_WBUF_QUEUED && g_se_wb[i].status != NDSP_WBUF_PLAYING) { slot = i; break; }
	if (slot < 0)
	{
		slot = 0;
		for (int i = 1; i < CH_SE_COUNT; i++)
			if (g_se_started[i] < g_se_started[slot]) slot = i;
	}
	int chn = CH_SE_FIRST + slot;
	ndspChnWaveBufClear(chn);
	chn_setup(chn, e->rate, pitch, vol);
	ndspWaveBuf* wb = &g_se_wb[slot];
	memset(wb, 0, sizeof(*wb));
	wb->data_pcm16 = e->data;
	wb->nsamples = e->frames;
	g_se_started[slot] = now;
	ndspChnWaveBufAdd(chn, wb);
}

static void se_stop_all(void)
{
	LightLock_Lock(&g_lock);
	for (int i = 0; i < LONG_SES; i++) stream_stop(&g_streams[S_SE + i]);
	LightLock_Unlock(&g_lock);
	for (int i = 0; i < CH_SE_COUNT; i++)
	{
		ndspChnWaveBufClear(CH_SE_FIRST + i);
		g_se_wb[i].status = NDSP_WBUF_FREE;
	}
}

/* ------------------------------------------------------------------------------------------ */
/* Ruby                                                                                        */

static bool audio_on(void)
{
	if (!g_ok) rgss_warn_once("Audio is off (DSP didn't start); sounds are skipped");
	return g_ok;
}

static float arg_pct(mrb_state* mrb, mrb_int argc, const mrb_value* argv, int i, double def)
{
	double v = i < argc && !mrb_nil_p(argv[i]) ? rgss_num(mrb, argv[i]) : def;
	if (v < 0) v = 0;
	return (float)(v / 100.0);
}

/* Opens the named sound for a stream (outside the lock). */
static bool open_named(const char* name, Decoder* d)
{
	char path[256];
	if (!rgss_find_file(name, audio_exts, path, sizeof(path)))
	{
		log_printf("Audio: %s not found\n", name);
		return false;
	}
	return dec_open(d, path);
}

/* bgm_play / bgs_play / me_play */
static mrb_value play_stream(mrb_state* mrb, int which, double def_vol, bool loop, bool has_pos)
{
	const char* name;
	const mrb_value* argv;
	mrb_int argc;
	mrb_get_args(mrb, "z*", &name, &argv, &argc);
	if (!audio_on()) return mrb_nil_value();
	float vol = arg_pct(mrb, argc, argv, 0, def_vol);
	float pitch = arg_pct(mrb, argc, argv, 1, 100);
	if (pitch < 0.05f) pitch = 0.05f;
	u32 pos = has_pos && argc > 2 && !mrb_nil_p(argv[2]) ? (u32)rgss_num(mrb, argv[2]) : 0;
	Stream* s = &g_streams[which];

	if (!*name)
	{
		LightLock_Lock(&g_lock);
		stream_stop(s);
		if (which == S_ME) bgm_release();
		LightLock_Unlock(&g_lock);
		return mrb_nil_value();
	}

	LightLock_Lock(&g_lock);
	if (which != S_ME && s->active && pos == 0 && !strcmp(s->name, name))
	{
		/* Same music again: RGSS keeps it playing and only changes volume and pitch. */
		s->vol = vol;
		s->pitch = pitch;
		s->fading = false;
		s->fade_mul = 1.0f;
		ndspChnSetRate(s->chn, (float)s->dec.rate * pitch);
		stream_apply_vol(s);
		LightLock_Unlock(&g_lock);
		return mrb_nil_value();
	}
	LightLock_Unlock(&g_lock);

	Decoder d;
	bool opened = open_named(name, &d);

	LightLock_Lock(&g_lock);
	if (!opened)
	{
		stream_stop(s);
		if (which == S_ME) bgm_release();
	}
	else if (which == S_ME)
	{
		Stream* b = &g_streams[S_BGM];
		if (b->active && !g_bgm_held)
		{
			b->paused = true;
			ndspChnSetPaused(b->chn, true);
		}
		g_bgm_held = true;
		stream_start(s, &d, name, vol, pitch, 0, false, false);
	}
	else
	{
		bool held = which == S_BGM && g_bgm_held;
		stream_start(s, &d, name, vol, pitch, pos, loop, held);
	}
	LightLock_Unlock(&g_lock);
	return mrb_nil_value();
}

static mrb_value stop_stream(int which)
{
	if (!g_ok) return mrb_nil_value();
	LightLock_Lock(&g_lock);
	stream_stop(&g_streams[which]);
	if (which == S_ME) bgm_release();
	LightLock_Unlock(&g_lock);
	return mrb_nil_value();
}

static mrb_value fade_stream(mrb_state* mrb, int which)
{
	mrb_value t;
	mrb_get_args(mrb, "o", &t);
	if (!g_ok) return mrb_nil_value();
	double ms = rgss_num(mrb, t);
	LightLock_Lock(&g_lock);
	Stream* s = &g_streams[which];
	if (s->active)
	{
		if (ms <= 0)
		{
			stream_stop(s);
			if (which == S_ME) bgm_release();
		}
		else stream_fade(s, s->fade_mul, 0.0f, (u32)ms, true);
	}
	LightLock_Unlock(&g_lock);
	return mrb_nil_value();
}

static mrb_value pos_stream(int which)
{
	if (!g_ok) return mrb_fixnum_value(0);
	LightLock_Lock(&g_lock);
	u32 p = stream_pos(&g_streams[which]);
	LightLock_Unlock(&g_lock);
	return mrb_fixnum_value(p);
}

static mrb_value a_setup_midi(mrb_state* mrb, mrb_value self) { (void)mrb; (void)self; return mrb_nil_value(); }
static mrb_value a_bgm_play(mrb_state* mrb, mrb_value self) { (void)self; return play_stream(mrb, S_BGM, 100, true, true); }
static mrb_value a_bgm_stop(mrb_state* mrb, mrb_value self) { (void)mrb; (void)self; return stop_stream(S_BGM); }
static mrb_value a_bgm_fade(mrb_state* mrb, mrb_value self) { (void)self; return fade_stream(mrb, S_BGM); }
static mrb_value a_bgm_pos(mrb_state* mrb, mrb_value self) { (void)mrb; (void)self; return pos_stream(S_BGM); }
static mrb_value a_bgs_play(mrb_state* mrb, mrb_value self) { (void)self; return play_stream(mrb, S_BGS, 80, true, true); }
static mrb_value a_bgs_stop(mrb_state* mrb, mrb_value self) { (void)mrb; (void)self; return stop_stream(S_BGS); }
static mrb_value a_bgs_fade(mrb_state* mrb, mrb_value self) { (void)self; return fade_stream(mrb, S_BGS); }
static mrb_value a_bgs_pos(mrb_state* mrb, mrb_value self) { (void)mrb; (void)self; return pos_stream(S_BGS); }
static mrb_value a_me_play(mrb_state* mrb, mrb_value self) { (void)self; return play_stream(mrb, S_ME, 100, false, false); }
static mrb_value a_me_stop(mrb_state* mrb, mrb_value self) { (void)mrb; (void)self; return stop_stream(S_ME); }
static mrb_value a_me_fade(mrb_state* mrb, mrb_value self) { (void)self; return fade_stream(mrb, S_ME); }

static mrb_value a_se_play(mrb_state* mrb, mrb_value self)
{
	(void)self;
	const char* name;
	const mrb_value* argv;
	mrb_int argc;
	mrb_get_args(mrb, "z*", &name, &argv, &argc);
	if (!*name || !audio_on()) return mrb_nil_value();
	float vol = arg_pct(mrb, argc, argv, 0, 80);
	float pitch = arg_pct(mrb, argc, argv, 1, 100);
	if (pitch < 0.05f) pitch = 0.05f;
	se_play(name, vol, pitch);
	return mrb_nil_value();
}

static mrb_value a_se_stop(mrb_state* mrb, mrb_value self)
{
	(void)mrb; (void)self;
	if (g_ok) se_stop_all();
	return mrb_nil_value();
}

/* Movie sound: Audio.__movie_play(name) -> true if it plays; __movie_pos -> seconds or nil. */
static mrb_value a_movie_play(mrb_state* mrb, mrb_value self)
{
	(void)self;
	const char* name;
	mrb_get_args(mrb, "z", &name);
	if (!g_ok) return mrb_false_value();
	static const char* const ogg[] = { ".ogg", NULL };
	char path[256];
	Decoder d;
	if (!rgss_find_file(name, ogg, path, sizeof(path)) || !dec_open(&d, path)) return mrb_false_value();
	LightLock_Lock(&g_lock);
	stream_start(&g_streams[S_MOVIE], &d, name, 1.0f, 1.0f, 0, false, false);
	LightLock_Unlock(&g_lock);
	return mrb_true_value();
}

static mrb_value a_movie_pos(mrb_state* mrb, mrb_value self)
{
	(void)self;
	if (!g_ok) return mrb_nil_value();
	LightLock_Lock(&g_lock);
	Stream* s = &g_streams[S_MOVIE];
	mrb_value r = s->active ? mrb_float_value(mrb, (double)stream_pos(s) / s->dec.rate) : mrb_nil_value();
	LightLock_Unlock(&g_lock);
	return r;
}

static mrb_value a_movie_stop(mrb_state* mrb, mrb_value self)
{
	(void)mrb; (void)self;
	return stop_stream(S_MOVIE);
}

/* ------------------------------------------------------------------------------------------ */

static bool audio_start(void)
{
	Result rc = ndspInit();
	if (R_FAILED(rc))
	{
		log_printf("\x1b[31mSound is off: ndspInit failed (0x%08lX).\n"
			"This 3DS needs sdmc:/3ds/dspfirm.cdc: run DSP1 once, then restart the game.\x1b[0m\n", rc);
		graphics_notice("Sound is off: sd:/3ds/dspfirm.cdc is missing.\n"
			"Run DSP1 once on this 3DS, then restart the game.", 10);
		return false;
	}
	ndspSetOutputMode(NDSP_OUTPUT_STEREO);
	static const int chans[S_COUNT] = { CH_BGM, CH_BGS, CH_ME, CH_MOVIE, CH_LONG_SE, CH_LONG_SE + 1, CH_LONG_SE + 2 };
	for (int i = 0; i < S_COUNT; i++)
	{
		Stream* s = &g_streams[i];
		memset(s, 0, sizeof(*s));
		s->chn = chans[i];
		for (int b = 0; b < NBUF; b++)
		{
			s->data[b] = linearAlloc(BUF_FRAMES * 4);
			if (!s->data[b])
			{
				log_printf("Audio off: no linear memory for stream buffers\n");
				for (int j = 0; j <= i; j++)
					for (int k = 0; k < NBUF; k++)
						if (g_streams[j].data[k]) { linearFree(g_streams[j].data[k]); g_streams[j].data[k] = NULL; }
				ndspExit();
				return false;
			}
		}
	}
	LightLock_Init(&g_lock);
	g_running = true;
	s32 prio = 0x30;
	svcGetThreadPriority(&prio, CUR_THREAD_HANDLE);
	if (prio > 0x18) prio--;
	g_thread = threadCreate(audio_thread, NULL, 128 * 1024, prio, 2, false);
	if (!g_thread) g_thread = threadCreate(audio_thread, NULL, 128 * 1024, prio, -2, false);
	if (!g_thread)
	{
		log_printf("Audio off: couldn't start the audio thread\n");
		g_running = false;
		for (int i = 0; i < S_COUNT; i++)
			for (int k = 0; k < NBUF; k++) { linearFree(g_streams[i].data[k]); g_streams[i].data[k] = NULL; }
		ndspExit();
		return false;
	}
	return true;
}

void audio_shutdown(void)
{
	if (!g_ok) return;
	g_running = false;
	threadJoin(g_thread, U64_MAX);
	threadFree(g_thread);
	g_thread = NULL;
	for (int i = 0; i < S_COUNT; i++)
	{
		stream_stop(&g_streams[i]);
		for (int k = 0; k < NBUF; k++) { linearFree(g_streams[i].data[k]); g_streams[i].data[k] = NULL; }
	}
	se_stop_all();
	while (g_se_cache)
	{
		SeEntry* e = g_se_cache;
		g_se_cache = e->next;
		linearFree(e->data);
		free(e);
	}
	g_se_bytes = 0;
	ndspExit();
	g_ok = false;
}

void rgss_init_audio(mrb_state* mrb)
{
	g_ok = audio_start();
	struct RClass* m = mrb_define_module(mrb, "Audio");
	mrb_define_module_function(mrb, m, "setup_midi", a_setup_midi, MRB_ARGS_NONE());
	mrb_define_module_function(mrb, m, "bgm_play", a_bgm_play, MRB_ARGS_ARG(1, 3));
	mrb_define_module_function(mrb, m, "bgm_stop", a_bgm_stop, MRB_ARGS_NONE());
	mrb_define_module_function(mrb, m, "bgm_fade", a_bgm_fade, MRB_ARGS_REQ(1));
	mrb_define_module_function(mrb, m, "bgm_pos", a_bgm_pos, MRB_ARGS_NONE());
	mrb_define_module_function(mrb, m, "bgs_play", a_bgs_play, MRB_ARGS_ARG(1, 3));
	mrb_define_module_function(mrb, m, "bgs_stop", a_bgs_stop, MRB_ARGS_NONE());
	mrb_define_module_function(mrb, m, "bgs_fade", a_bgs_fade, MRB_ARGS_REQ(1));
	mrb_define_module_function(mrb, m, "bgs_pos", a_bgs_pos, MRB_ARGS_NONE());
	mrb_define_module_function(mrb, m, "me_play", a_me_play, MRB_ARGS_ARG(1, 2));
	mrb_define_module_function(mrb, m, "me_stop", a_me_stop, MRB_ARGS_NONE());
	mrb_define_module_function(mrb, m, "me_fade", a_me_fade, MRB_ARGS_REQ(1));
	mrb_define_module_function(mrb, m, "se_play", a_se_play, MRB_ARGS_ARG(1, 2));
	mrb_define_module_function(mrb, m, "se_stop", a_se_stop, MRB_ARGS_NONE());
	mrb_define_module_function(mrb, m, "__movie_play", a_movie_play, MRB_ARGS_REQ(1));
	mrb_define_module_function(mrb, m, "__movie_pos", a_movie_pos, MRB_ARGS_NONE());
	mrb_define_module_function(mrb, m, "__movie_stop", a_movie_stop, MRB_ARGS_NONE());
}

#endif
