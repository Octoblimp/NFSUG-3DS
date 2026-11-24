/* NFSUG-3DS: new for UG1 (2026-11-12, TASKS.md #31). EA-XA v2 decoder; see eaxa.h. */
#include "eaxa.h"

// c1 = k_coef[index], c2 = k_coef[index + 4]; indices above 3 do not occur in EA's encoder output
// but are read as ffmpeg reads them (its ea_adpcm_table).
static const int32_t k_coef[20] = { 0, 240, 460, 392, 0, 0, -208, -220, 0, 1, 3, 4, 7, 8, 10, 11, 0, -1, -3, -4 };

static int16_t clamp16(int32_t v) {
	return (int16_t)(v < -32768 ? -32768 : v > 32767 ? 32767 : v);
}

static int16_t be16(const uint8_t* p) {
	return (int16_t)((p[0] << 8) | p[1]);
}

int eaxa_decode(EaxaChannel* c, const uint8_t* src, size_t len, int16_t* out, int stride, int samples) {
	size_t pos = 0;
	int done = 0;
	while (done < samples) {
		if (pos >= len)
			return -1;
		const int n = samples - done < EAXA_FRAME_SAMPLES ? samples - done : EAXA_FRAME_SAMPLES;
		const uint8_t info = src[pos];
		if (info == 0xEE) {
			if (pos + 61 > len)
				return -1;
			const uint8_t* f = src + pos + 1;
			c->h1 = be16(f);
			c->h2 = be16(f + 2);
			for (int i = 0; i < n; i++)
				out[(done + i) * stride] = be16(f + 4 + 2 * i);
			pos += 61;
		} else {
			if (pos + 15 > len)
				return -1;
			const uint8_t* f = src + pos + 1;
			const int32_t c1 = k_coef[info >> 4], c2 = k_coef[(info >> 4) + 4];
			const int shift = (info & 0x0F) + 8;
			int32_t h1 = c->h1, h2 = c->h2;
			for (int i = 0; i < EAXA_FRAME_SAMPLES; i++) {
				const int nib = (f[i >> 1] >> ((i & 1) ? 0 : 4)) & 0x0F;
				int32_t s = (int32_t)((uint32_t)nib << 28) >> shift;
				s = clamp16((s + c1 * h1 + c2 * h2) >> 8);
				h2 = h1;
				h1 = s;
				if (i < n)
					out[(done + i) * stride] = (int16_t)s;
			}
			c->h1 = h1;
			c->h2 = h2;
			pos += 15;
		}
		done += n;
	}
	return (int)pos;
}

bool ea_parse_schl(const uint8_t* p, size_t len, EaStreamHeader* h) {
	h->rate = 22050;
	h->channels = 1;
	h->samples = 0;
	h->version = 0;
	h->codec = -1;
	h->dataOffset = 0;
	if (len < 4 || p[0] != 'P' || p[1] != 'T')
		return false;
	size_t i = 4;
	while (i < len) {
		const uint8_t tag = p[i++];
		if (tag == 0xFF)
			break;
		if (tag == 0xFC || tag == 0xFD || tag == 0xFE) // section markers without a value
			continue;
		if (i >= len)
			return false;
		const uint8_t n = p[i++];
		if (i + n > len)
			return false;
		uint32_t v = 0;
		for (uint8_t k = 0; k < n && k < 4; k++)
			v = v << 8 | p[i + k];
		i += n;
		switch (tag) {
		case 0x80: h->version = (int)v; break;
		case 0x82: h->channels = (int)v; break;
		case 0x84: h->rate = v; break;
		case 0x85: h->samples = v; break;
		case 0xA0: h->codec = (int)v; break;
		case 0x88: h->dataOffset = v; break;
		default: break;
		}
	}
	return h->channels >= 1 && h->channels <= 2 && h->rate >= 8000 && h->rate <= 48000;
}

static uint32_t le32(const uint8_t* p) {
	return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

int eaxa_decode_scdl(EaxaChannel* ch, int channels, const uint8_t* p, size_t len, int16_t* out,
		int maxSamples) {
	const size_t table = 4 + 4 * (size_t)channels;
	if (channels < 1 || channels > 2 || len < table)
		return -1;
	uint32_t n = le32(p);
	if (n > (uint32_t)maxSamples)
		n = (uint32_t)maxSamples;
	for (int c = 0; c < channels; c++) {
		const uint32_t off = le32(p + 4 + 4 * c);
		if (table + off >= len)
			return -1;
		if (eaxa_decode(&ch[c], p + table + off, len - table - off, out + c, channels, (int)n) < 0)
			return -1;
	}
	return (int)n;
}

static uint16_t le16(const uint8_t* p) {
	return (uint16_t)(p[0] | p[1] << 8);
}

static size_t bnk_table(const uint8_t* p) {
	return p[4] >= 4 ? 0x14 : 0x0C;
}

int ea_bnk_count(const uint8_t* p, size_t len) {
	if (len < 0x14 || p[0] != 'B' || p[1] != 'N' || p[2] != 'K' || p[3] != 'l')
		return -1;
	const int n = le16(p + 6);
	return bnk_table(p) + 4 * (size_t)n <= len ? n : -1;
}

bool ea_bnk_entry(const uint8_t* p, size_t len, int i, EaStreamHeader* h) {
	const int n = ea_bnk_count(p, len);
	if (i < 0 || i >= n)
		return false;
	const size_t slot = bnk_table(p) + 4 * (size_t)i;
	const uint32_t off = le32(p + slot);
	if (!off || slot + off >= len)
		return false;
	return ea_parse_schl(p + slot + off, len - slot - off, h) && h->dataOffset && h->dataOffset < len;
}
