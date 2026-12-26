/*
 *  GDSII Stream Format, release 6 (Calma) - see ecad.h. Records of a length, a
 *  kind and big-endian values: a library of cells ("structures") that hold
 *  polygons, paths and references to one another.
 */

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "ecad.h"

enum
{
	ENDLIB = 0x04, BGNSTR = 0x05, STRNAME = 0x06, ENDSTR = 0x07, BOUNDARY = 0x08, PATH = 0x09, SREF = 0x0A, AREF = 0x0B, TEXT = 0x0C,
	LAYER = 0x0D, DATATYPE = 0x0E, WIDTH = 0x0F, XY = 0x10, ENDEL = 0x11, SNAME = 0x12, COLROW = 0x13, NODE = 0x15, STRANS = 0x1A,
	MAG = 0x1B, ANGLE = 0x1C, PATHTYPE = 0x21, BOX = 0x2D, BOXTYPE = 0x2E, BGNEXTN = 0x30, ENDEXTN = 0x31
};

static unsigned int rd16(const unsigned char *p) { return (unsigned int)p[0] << 8 | p[1]; }
static int32_t rd32(const unsigned char *p) { return (int32_t)((uint32_t)rd16(p) << 16 | rd16(p + 2)); }

/* A sign, a power of 16 and 56 bits: the floats of older mainframes. */
static double rd_real(const unsigned char *p)
{
	double v = 0;
	int i;
	for (i = 1; i < 8; i++)
		v = v * 256 + p[i];
	v = ldexp(v, 4 * ((p[0] & 127) - 64) - 56);
	return p[0] & 128 ? -v : v;
}

static size_t string_length(const unsigned char *p, size_t n)
{
	while (n && !p[n - 1])
		n--;
	return n;
}

int ecad_read_gds(EcadLayout *l, const unsigned char *data, size_t size)
{
	size_t at = 0, npoints = 0, cpoints = 0;
	int64_t *points = NULL;
	int kind = 0, layer = 0, datatype = 0, pathtype = 0, cols = 0, rows = 0, waits = 0, in_cell = 0, err = ECAD_OK;
	double width = 0, begin = 0, end = 0;
	int64_t name = 0;
	EcadRef ref;

	memset(&ref, 0, sizeof(ref));
	while (size - at >= 4)
	{
		const size_t length = rd16(data + at);
		const int record = data[at + 2];
		const unsigned char *p = data + at + 4;
		size_t n = length - 4, i;
		if (!length)
			break;                   /* tapes are filled up with zeros */
		if (length < 4 || length > size - at)
		{
			err = ECAD_ERR_BITSTREAM;
			break;
		}
		at += length;
		switch (record)
		{
		case ENDLIB:
			at = size;
			break;
		case BGNSTR:
			waits = 1;
			break;
		case STRNAME:
			if (!waits)
				break;
			waits = 0;
			in_cell = 1;
			name = ecad_name(l, (const char *)p, string_length(p, n));
			if (name < 0 || !ecad_cell_begin(l, (uint32_t)name))
				err = ECAD_ERR_MEMORY;
			break;
		case ENDSTR:
			in_cell = kind = 0;
			break;
		case BOUNDARY:
		case PATH:
		case SREF:
		case AREF:
		case TEXT:
		case NODE:
		case BOX:
			kind = record;
			layer = datatype = pathtype = cols = rows = 0;
			width = begin = end = 0;
			npoints = 0;
			memset(&ref, 0, sizeof(ref));
			ref.mag = 1;
			ref.cell = UINT32_MAX;
			break;
		case LAYER:
			if (n >= 2)
				layer = (int)rd16(p);
			break;
		case DATATYPE:
		case BOXTYPE:
			if (n >= 2)
				datatype = (int)rd16(p);
			break;
		case WIDTH:
			if (n >= 4)
				width = fabs((double)rd32(p));       /* less than 0: not magnified, which is not done */
			break;
		case PATHTYPE:
			if (n >= 2)
				pathtype = (int)rd16(p);
			break;
		case BGNEXTN:
			if (n >= 4)
				begin = rd32(p);
			break;
		case ENDEXTN:
			if (n >= 4)
				end = rd32(p);
			break;
		case SNAME:
			name = ecad_name(l, (const char *)p, string_length(p, n));
			if (name < 0)
				err = ECAD_ERR_MEMORY;
			else
				ref.cell = (uint32_t)name;
			break;
		case COLROW:
			if (n >= 4)
			{
				cols = (int)rd16(p);
				rows = (int)rd16(p + 2);
			}
			break;
		case STRANS:
			if (n >= 2)
				ref.flip = p[0] >> 7;
			break;
		case MAG:
			if (n >= 8)
				ref.mag = rd_real(p);
			break;
		case ANGLE:
			if (n >= 8)
				ref.angle = rd_real(p);
			break;
		case XY:
			/* large polygons go on in a second one */
			n /= 8;
			if (!ecad_grow(&points, &cpoints, npoints, 2 * n, sizeof(int64_t)))
			{
				err = ECAD_ERR_MEMORY;
				break;
			}
			for (i = 0; i < 2 * n; i++)
				points[npoints++] = rd32(p + 4 * i);
			break;
		case ENDEL:
			if (in_cell && npoints && (kind == BOUNDARY || kind == BOX || kind == PATH))
			{
				const int64_t k = ecad_layer(l, (uint32_t)layer, (uint32_t)datatype);
				int ok = k >= 0;
				if (ok && kind == PATH)
				{
					if (pathtype == 1 || pathtype == 2)
						begin = end = pathtype == 2 ? width / 2 : 0;
					else if (pathtype != 4)
						begin = end = 0;
					ok = ecad_add_path(l, (uint32_t)k, points, npoints / 2, width / 2, begin, end, pathtype == 1, 0);
				}
				else if (ok)
					ok = ecad_add_polygon(l, (uint32_t)k, points, npoints / 2, 0, 0);
				if (!ok)
					err = ECAD_ERR_MEMORY;
			}
			else if (in_cell && npoints && ref.cell != UINT32_MAX && (kind == SREF || kind == AREF))
			{
				ref.x = (double)points[0];
				ref.y = (double)points[1];
				if (kind == AREF && npoints >= 6 && cols && rows)
				{
					EcadRep *r;
					if (!ecad_grow(&l->reps, &l->creps, l->nreps, 1, sizeof(EcadRep)))
					{
						err = ECAD_ERR_MEMORY;
						break;
					}
					ref.rep = (uint32_t)l->nreps;
					r = &l->reps[l->nreps++];
					memset(r, 0, sizeof(*r));
					r->n = (uint32_t)cols;
					r->m = (uint32_t)rows;
					r->ax = (int32_t)ecad_round((double)(points[2] - points[0]) / cols);
					r->ay = (int32_t)ecad_round((double)(points[3] - points[1]) / cols);
					r->bx = (int32_t)ecad_round((double)(points[4] - points[0]) / rows);
					r->by = (int32_t)ecad_round((double)(points[5] - points[1]) / rows);
				}
				if (!ecad_add_ref(l, &ref))
					err = ECAD_ERR_MEMORY;
			}
			kind = 0;
			break;
		default:
			break;
		}
		if (err != ECAD_OK)
			break;
	}
	free(points);
	/* cut short: what is there is drawn */
	return err == ECAD_ERR_BITSTREAM && l->npoly ? ECAD_OK : err;
}
