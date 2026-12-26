/*
 *  Which of the drawings a file is, and its picture - see ecad.h.
 */

#include <stdlib.h>
#include <string.h>
#include <zlib.h>

#include "ecad.h"

#define MOST_INFLATED ((size_t)3 << 29)      /* 1.5 GB */

unsigned char *ecad_inflate(const unsigned char *in, size_t in_size, int gzip, size_t most, size_t *size)
{
	/* a compressed byte is worth some thousand at most */
	size_t room = gzip ? in_size * 5 + 65536 : most, n = 0;
	unsigned char *out;
	z_stream z;
	int res = Z_OK;
	memset(&z, 0, sizeof(z));
	if (room > most)
		room = most;
	if (!gzip && most / 1040 > in_size)
		return NULL;
	out = malloc(room);
	if (!out || inflateInit2(&z, gzip ? 15 + 16 : -15) != Z_OK)
	{
		free(out);
		return NULL;
	}
	z.next_in = (Bytef *)in;
	z.avail_in = (uInt)in_size;
	while (res != Z_STREAM_END)
	{
		if (n == room)
		{
			unsigned char *p;
			if (room >= most)
				break;
			room = room > most / 2 ? most : room * 2;
			p = realloc(out, room);
			if (!p)
			{
				inflateEnd(&z);
				free(out);
				return NULL;
			}
			out = p;
		}
		z.next_out = out + n;
		z.avail_out = (uInt)(room - n);
		res = inflate(&z, Z_NO_FLUSH);
		n = room - z.avail_out;
		if (res == Z_STREAM_END && gzip && z.avail_in > 18)
		{
			/* a file may be made of several */
			if (inflateReset(&z) != Z_OK)
				break;
			res = Z_OK;
		}
		else if (res != Z_OK && res != Z_STREAM_END)
			break;
	}
	inflateEnd(&z);
	/* cut short: what is there may be enough */
	if (!n || (!gzip && n < most))
	{
		free(out);
		return NULL;
	}
	*size = n;
	return out;
}

static int has(const unsigned char *data, size_t size, const char *s)
{
	const size_t n = strlen(s);
	size_t i;
	for (i = 0; i + n <= size; i++)
		if (data[i] == (unsigned char)s[0] && !memcmp(data + i, s, n))
			return 1;
	return 0;
}

EcadKind ecad_kind(const unsigned char *data, size_t size)
{
	const size_t head = size < 4096 ? size : 4096;
	size_t i = 0, odd = 0;
	if (size >= 6 && data[0] == 0 && data[1] == 6 && data[2] == 0 && data[3] == 2)
		return ECAD_GDS;                  /* its HEADER record */
	if (size >= 13 && !memcmp(data, "%SEMI-OASIS\r\n", 13))
		return ECAD_OASIS;
	if (size >= 18 && data[0] == 0x1F && data[1] == 0x8B)
		return ECAD_GZIP;
	for (i = 0; i < head; i++)
		odd += data[i] < 9 || (data[i] > 13 && data[i] < 32) || data[i] == 127;
	if (odd > head / 100)
		return ECAD_NONE;
	for (i = 0; i < head && data[i] <= ' '; i++)
		;
	if (has(data, head, "%FS") || has(data, head, "%MOIN*") || has(data, head, "%MOMM*") || has(data, head, "%ADD") || has(data, head, "%TF."))
		return ECAD_GERBER;
	if (has(data + i, head - i, "M48") || has(data, head, "FILE_FORMAT="))
		return ECAD_DRILL;
	if (i < head && (data[i] == 'G' || data[i] == '%' || data[i] == '*') && has(data, head, "*") && (has(data, head, "D02*") || has(data, head, "D01*") || has(data, head, "D03*") || has(data, head, "D2*") || has(data, head, "G04 ")))
		return ECAD_GERBER;
	if (i < head && (data[i] == '%' || data[i] == 'T' || data[i] == 'M' || data[i] == 'G') && has(data, head, "M30") && has(data, head, "X") && has(data, head, "T"))
		return ECAD_DRILL;
	return ECAD_NONE;
}

int ecad_draw(const unsigned char *data, size_t size, const char *ext, EcadPicture *pic)
{
	unsigned char *owned = NULL;
	EcadKind kind = ecad_kind(data, size);
	int err = ECAD_ERR_BITSTREAM;
	memset(pic, 0, sizeof(*pic));
	if (kind == ECAD_GZIP)
	{
		owned = ecad_inflate(data, size, 1, MOST_INFLATED, &size);
		if (!owned)
			return ECAD_ERR_BITSTREAM;
		data = owned;
		kind = ecad_kind(data, size);
	}
	if (kind == ECAD_GDS || kind == ECAD_OASIS)
	{
		EcadLayout l;
		err = ecad_layout_init(&l) ? ECAD_OK : ECAD_ERR_MEMORY;
		if (err == ECAD_OK)
			err = kind == ECAD_GDS ? ecad_read_gds(&l, data, size) : ecad_read_oasis(&l, data, size);
		/* the file is no longer of use, and may be most of the memory */
		free(owned);
		owned = NULL;
		if (err == ECAD_OK)
			err = ecad_layout_finish(&l);
		if (err == ECAD_OK)
			err = ecad_layout_draw(&l, pic);
		ecad_layout_free(&l);
	}
	else if (kind == ECAD_GERBER)
		err = ecad_draw_gerber(data, size, ext, pic);
	else if (kind == ECAD_DRILL)
		err = ecad_draw_drill(data, size, pic);
	free(owned);
	return err;
}
