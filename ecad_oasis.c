/*
 *  OASIS (SEMI P39): what follows GDSII. The same cells and polygons, but every
 *  value that repeats the one before is left out, numbers are as short as they
 *  can be, and blocks are compressed - see ecad.h.
 */

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "ecad.h"

#define MAX_BLOCK ((size_t)1 << 30)

typedef struct
{
	const unsigned char *p, *end;
	int bad;
} In;

typedef struct
{
	EcadLayout *l;
	int err;
	/* values that go on until they change: known tells which there are */
	uint32_t known;
	int relative;
	int64_t px, py, gx, gy, tx, ty;
	uint32_t place_cell, layer, datatype;
	int64_t w, h, half, begin, end, radius;
	unsigned int ctrapezoid;
	uint32_t rep;
	int64_t *poly, *path;            /* point lists */
	size_t npoly, npath, cpoly, cpath;
	uint32_t implicit;               /* the next number of a cell name */
	int in_cell, over;
} Oasis;

enum { K_CELL = 1, K_LAYER = 2, K_DATATYPE = 4, K_W = 8, K_H = 16, K_HALF = 32, K_BEGIN = 64, K_END = 128, K_RADIUS = 256, K_TRAPEZOID = 512, K_REP = 1024, K_POLY = 2048, K_PATH = 4096 };

static uint64_t get(In *in)
{
	uint64_t v = 0;
	int shift = 0;
	while (in->p < in->end)
	{
		const unsigned char b = *in->p++;
		if (shift < 63)
			v |= (uint64_t)(b & 127) << shift;
		else if (b & 127)
			in->bad = 1;
		if (!(b & 128))
			return v;
		shift = shift < 63 ? shift + 7 : 63;
	}
	in->bad = 1;
	return 0;
}

/* Kept far from where sums of them would not fit. */
static int64_t bounded(uint64_t v)
{
	return v > ((uint64_t)1 << 40) ? (int64_t)1 << 40 : (int64_t)v;
}

static int64_t get_signed(In *in)
{
	const uint64_t v = get(in);
	return v & 1 ? -bounded(v >> 1) : bounded(v >> 1);
}

static uint32_t get32(In *in)
{
	const uint64_t v = get(in);
	return v > UINT32_MAX ? UINT32_MAX : (uint32_t)v;
}

static double real_of(In *in, uint64_t kind)
{
	double v = 0, w;
	int i;
	switch (kind)
	{
	case 0: return (double)get(in);
	case 1: return -(double)get(in);
	case 2: v = (double)get(in); return v ? 1 / v : 0;
	case 3: v = (double)get(in); return v ? -1 / v : 0;
	case 4:
	case 5:
		v = (double)get(in);
		w = (double)get(in);
		return w ? (kind == 5 ? -v : v) / w : 0;
	case 6:
	case 7:
	{
		const int n = kind == 6 ? 4 : 8;
		uint64_t b = 0;
		if (in->end - in->p < n)
			break;
		for (i = 0; i < n; i++)
			b |= (uint64_t)in->p[i] << (8 * i);
		in->p += n;
		if (n == 4)
		{
			const uint32_t b32 = (uint32_t)b;
			float f;
			memcpy(&f, &b32, 4);
			return f;
		}
		memcpy(&v, &b, 8);
		return v;
	}
	default:
		break;
	}
	in->bad = 1;
	return 0;
}

static const char *get_string(In *in, size_t *n)
{
	const uint64_t length = get(in);
	const char *s = (const char *)in->p;
	*n = 0;
	if (in->bad || length > (uint64_t)(in->end - in->p))
	{
		in->bad = 1;
		return "";
	}
	in->p += length;
	*n = (size_t)length;
	return s;
}

static const signed char way[8][2] = {{1, 0}, {0, 1}, {-1, 0}, {0, -1}, {1, 1}, {-1, 1}, {-1, -1}, {1, -1}};

static void get_delta(In *in, int64_t *x, int64_t *y)
{
	const uint64_t v = get(in);
	if (v & 1)
	{
		*x = v & 2 ? -bounded(v >> 2) : bounded(v >> 2);
		*y = get_signed(in);
	}
	else
	{
		*x = way[v >> 1 & 7][0] * bounded(v >> 4);
		*y = way[v >> 1 & 7][1] * bounded(v >> 4);
	}
}

static int32_t fit(int64_t v)
{
	return v > INT32_MAX ? INT32_MAX : v < -INT32_MAX ? -INT32_MAX : (int32_t)v;
}

static void get_rep(Oasis *o, In *in)
{
	EcadLayout *l = o->l;
	const uint64_t kind = get(in);
	EcadRep r;
	int64_t x = 0, y = 0, u, v;
	uint64_t n, i, grid = 1;
	if (!kind)
	{
		if (!(o->known & K_REP))
			in->bad = 1;
		return;
	}
	memset(&r, 0, sizeof(r));
	r.n = r.m = 1;
	switch (kind)
	{
	case 1:
		r.n = get32(in);
		r.m = get32(in);
		r.ax = fit(bounded(get(in)));
		r.by = fit(bounded(get(in)));
		break;
	case 2:
	case 3:
		r.n = get32(in);
		*(kind == 2 ? &r.ax : &r.ay) = fit(bounded(get(in)));
		break;
	case 8:
		r.n = get32(in);
		r.m = get32(in);
		get_delta(in, &x, &y);
		r.ax = fit(x);
		r.ay = fit(y);
		get_delta(in, &x, &y);
		r.bx = fit(x);
		r.by = fit(y);
		break;
	case 9:
		r.n = get32(in);
		get_delta(in, &x, &y);
		r.ax = fit(x);
		r.ay = fit(y);
		break;
	case 4:
	case 5:
	case 6:
	case 7:
	case 10:
	case 11:
		/* each value is at least one byte */
		n = get(in);
		if (kind == 5 || kind == 7 || kind == 11)
			grid = (uint64_t)bounded(get(in));
		if (in->bad || n >= (uint64_t)(in->end - in->p) || l->nplaces / 2 + n + 2 > UINT32_MAX)
		{
			in->bad = 1;
			return;
		}
		if (!ecad_grow(&l->places, &l->cplaces, l->nplaces, 2 * ((size_t)n + 2), sizeof(int32_t)))
		{
			o->err = ECAD_ERR_MEMORY;
			return;
		}
		r.first = (uint32_t)(l->nplaces / 2);
		r.n = (uint32_t)n + 2;
		r.m = 0;
		l->places[l->nplaces++] = 0;
		l->places[l->nplaces++] = 0;
		for (i = 0; i <= n; i++)
		{
			u = v = 0;
			if (kind < 6)
				u = bounded(get(in));
			else if (kind < 8)
				v = bounded(get(in));
			else
				get_delta(in, &u, &v);
			x = fit(x + fit(u * (int64_t)(grid > 1 << 22 ? 1 << 22 : grid)));
			y = fit(y + fit(v * (int64_t)(grid > 1 << 22 ? 1 << 22 : grid)));
			l->places[l->nplaces++] = (int32_t)x;
			l->places[l->nplaces++] = (int32_t)y;
		}
		break;
	default:
		in->bad = 1;
		return;
	}
	if (kind < 4 || kind == 8 || kind == 9)
	{
		if (r.n > INT32_MAX || r.m > INT32_MAX)
		{
			in->bad = 1;
			return;
		}
		r.n += 2;
		if (kind == 1 || kind == 8)
			r.m += 2;
	}
	if (l->nreps >= UINT32_MAX || !ecad_grow(&l->reps, &l->creps, l->nreps, 1, sizeof(EcadRep)))
	{
		o->err = ECAD_ERR_MEMORY;
		return;
	}
	o->rep = (uint32_t)l->nreps;
	l->reps[l->nreps++] = r;
	o->known |= K_REP;
}

/* A list of points from 0,0 on. That of a polygon gets the corner left out. */
static void get_points(Oasis *o, In *in, int polygon)
{
	int64_t **list = polygon ? &o->poly : &o->path, *q, x = 0, y = 0, dx = 0, dy = 0, u, v;
	size_t *count = polygon ? &o->npoly : &o->npath, *room = polygon ? &o->cpoly : &o->cpath;
	const uint64_t kind = get(in), n = get(in);
	uint64_t i;
	if (in->bad || kind > 5 || n > (uint64_t)(in->end - in->p))
	{
		in->bad = 1;
		return;
	}
	if (!ecad_grow(list, room, 0, 2 * ((size_t)n + 2), sizeof(int64_t)))
	{
		o->err = ECAD_ERR_MEMORY;
		return;
	}
	q = *list;
	*q++ = 0;
	*q++ = 0;
	for (i = 0; i < n; i++)
	{
		u = v = 0;
		if (kind < 2)
			*((i & 1) == kind ? &u : &v) = get_signed(in);
		else if (kind < 4)
		{
			const uint64_t b = get(in);
			const int bits = kind == 2 ? 2 : 3, k = (int)(b & (kind == 2 ? 3 : 7));
			u = way[k][0] * bounded(b >> bits);
			v = way[k][1] * bounded(b >> bits);
		}
		else
			get_delta(in, &u, &v);
		if (kind == 5)
		{
			dx = fit(dx + u);
			dy = fit(dy + v);
			u = dx;
			v = dy;
		}
		x = fit(x + u);
		y = fit(y + v);
		*q++ = x;
		*q++ = y;
	}
	*count = (size_t)n + 1;
	if (polygon && kind < 2)
	{
		*q++ = kind ? x : 0;
		*q++ = kind ? 0 : y;
		++*count;
	}
	o->known |= polygon ? K_POLY : K_PATH;
}

static void get_place(Oasis *o, In *in, int info, int bit_x, int bit_y, int bit_rep, int64_t *x, int64_t *y, uint32_t *rep)
{
	int64_t v;
	if (info & bit_x)
	{
		v = get_signed(in);
		*x = fit(o->relative ? *x + v : v);
	}
	if (info & bit_y)
	{
		v = get_signed(in);
		*y = fit(o->relative ? *y + v : v);
	}
	*rep = 0;
	if (info & bit_rep)
	{
		get_rep(o, in);
		*rep = o->rep;
	}
}

static void get_layer(Oasis *o, In *in, int info)
{
	if (info & 1)
	{
		o->layer = get32(in);
		o->known |= K_LAYER;
	}
	if (info & 2)
	{
		o->datatype = get32(in);
		o->known |= K_DATATYPE;
	}
}

/* xy is moved to the place of the shape. */
static void add(Oasis *o, In *in, uint32_t needs, int64_t *xy, size_t n, uint32_t rep)
{
	int64_t layer;
	size_t i;
	if ((o->known & (needs | K_LAYER | K_DATATYPE)) != (needs | K_LAYER | K_DATATYPE))
		in->bad = 1;
	if (in->bad || o->err || !o->in_cell)
		return;
	for (i = 0; i < n; i++)
	{
		xy[2 * i] += o->gx;
		xy[2 * i + 1] += o->gy;
	}
	layer = ecad_layer(o->l, o->layer, o->datatype);
	if (layer < 0 || !ecad_add_polygon(o->l, (uint32_t)layer, xy, n, rep, 0))
		o->err = ECAD_ERR_MEMORY;
}

/* The corners of the trapezoids that have a number, as multiples of w and h. */
static const signed char ctrapezoids[26][4][4] = {
	{{0, 0, 0, 0}, {0, 0, 0, 1}, {1, -1, 0, 1}, {1, 0, 0, 0}},
	{{0, 0, 0, 0}, {0, 0, 0, 1}, {1, 0, 0, 1}, {1, -1, 0, 0}},
	{{0, 0, 0, 0}, {0, 1, 0, 1}, {1, 0, 0, 1}, {1, 0, 0, 0}},
	{{0, 1, 0, 0}, {0, 0, 0, 1}, {1, 0, 0, 1}, {1, 0, 0, 0}},
	{{0, 0, 0, 0}, {0, 1, 0, 1}, {1, -1, 0, 1}, {1, 0, 0, 0}},
	{{0, 1, 0, 0}, {0, 0, 0, 1}, {1, 0, 0, 1}, {1, -1, 0, 0}},
	{{0, 0, 0, 0}, {0, 1, 0, 1}, {1, 0, 0, 1}, {1, -1, 0, 0}},
	{{0, 1, 0, 0}, {0, 0, 0, 1}, {1, -1, 0, 1}, {1, 0, 0, 0}},
	{{0, 0, 0, 0}, {0, 0, 0, 1}, {1, 0, -1, 1}, {1, 0, 0, 0}},
	{{0, 0, 0, 0}, {0, 0, -1, 1}, {1, 0, 0, 1}, {1, 0, 0, 0}},
	{{0, 0, 0, 0}, {0, 0, 0, 1}, {1, 0, 0, 1}, {1, 0, 1, 0}},
	{{0, 0, 1, 0}, {0, 0, 0, 1}, {1, 0, 0, 1}, {1, 0, 0, 0}},
	{{0, 0, 0, 0}, {0, 0, 0, 1}, {1, 0, -1, 1}, {1, 0, 1, 0}},
	{{0, 0, 1, 0}, {0, 0, -1, 1}, {1, 0, 0, 1}, {1, 0, 0, 0}},
	{{0, 0, 0, 0}, {0, 0, -1, 1}, {1, 0, 0, 1}, {1, 0, 1, 0}},
	{{0, 0, 1, 0}, {0, 0, 0, 1}, {1, 0, -1, 1}, {1, 0, 0, 0}},
	{{0, 0, 0, 0}, {0, 0, 1, 0}, {1, 0, 0, 0}, {1, 0, 0, 0}},
	{{0, 0, 0, 0}, {0, 0, 1, 0}, {1, 0, 1, 0}, {1, 0, 1, 0}},
	{{0, 0, 0, 0}, {1, 0, 1, 0}, {1, 0, 0, 0}, {1, 0, 0, 0}},
	{{0, 0, 1, 0}, {1, 0, 1, 0}, {1, 0, 0, 0}, {1, 0, 0, 0}},
	{{0, 0, 0, 0}, {0, 1, 0, 1}, {0, 2, 0, 0}, {0, 2, 0, 0}},
	{{0, 0, 0, 1}, {0, 2, 0, 1}, {0, 1, 0, 0}, {0, 1, 0, 0}},
	{{0, 0, 0, 0}, {0, 0, 2, 0}, {1, 0, 1, 0}, {1, 0, 1, 0}},
	{{0, 0, 1, 0}, {1, 0, 2, 0}, {1, 0, 0, 0}, {1, 0, 0, 0}},
	{{0, 0, 0, 0}, {0, 0, 0, 1}, {1, 0, 0, 1}, {1, 0, 0, 0}},
	{{0, 0, 0, 0}, {0, 0, 1, 0}, {1, 0, 1, 0}, {1, 0, 0, 0}}};

static void skip_property(In *in)
{
	const int info = in->p < in->end ? *in->p++ : 0;
	uint64_t n = (uint64_t)info >> 4;
	size_t length;
	if (info & 4)
	{
		if (info & 2)
			get(in);
		else
			get_string(in, &length);
	}
	if (info & 8)
		return;                      /* the same values as before */
	if (n == 15)
		n = get(in);
	while (n-- && !in->bad)
	{
		const uint64_t kind = get(in);
		if (kind < 8)
			real_of(in, kind);
		else if (kind >= 10 && kind <= 12)
			get_string(in, &length);
		else if (kind < 16)
			get(in);
		else
			in->bad = 1;
	}
}

static void add_number(Oasis *o, uint32_t number, uint32_t name)
{
	EcadLayout *l = o->l;
	if (number & ECAD_BY_NUMBER || o->err)
		return;
	if (!ecad_grow(&l->number, &l->cnumber, l->nnumber, 1, sizeof(*l->number)))
	{
		o->err = ECAD_ERR_MEMORY;
		return;
	}
	l->number[l->nnumber].number = number;
	l->number[l->nnumber++].name = name;
}

static void read_records(Oasis *o, In *in, int in_block)
{
	EcadLayout *l = o->l;
	size_t length;
	const char *s;
	int64_t name, xy[128];
	uint32_t rep;
	int info, i;
	while (in->p < in->end && !in->bad && !o->err && !o->over)
	{
		const uint64_t record = get(in);
		info = 0;
		if (record >= 17 && record <= 27)
		{
			if (in->p == in->end)
				break;
			info = *in->p++;
		}
		switch (record)
		{
		case 0:
			break;
		case 1:
			get_string(in, &length);
			real_of(in, get(in));
			if (!get(in))
				for (i = 0; i < 12; i++)
					get(in);
			break;
		case 2:
			o->over = 1;
			break;
		case 3:
		case 4:
			s = get_string(in, &length);
			name = ecad_name(l, s, length);
			if (name < 0)
				o->err = ECAD_ERR_MEMORY;
			else
				add_number(o, record == 3 ? o->implicit++ : get32(in), (uint32_t)name);
			break;
		case 5:
		case 6:
		case 7:
		case 8:
		case 9:
		case 10:
			get_string(in, &length);
			if (!(record & 1))
				get(in);
			break;
		case 11:
		case 12:
			get_string(in, &length);
			for (i = 0; i < 2; i++)
			{
				const uint64_t kind = get(in);
				if (kind)
					get(in);
				if (kind == 4)
					get(in);
			}
			break;
		case 13:
		case 14:
			if (record == 14)
			{
				s = get_string(in, &length);
				name = ecad_name(l, s, length);
			}
			else
				name = (int64_t)((get32(in) & ~ECAD_BY_NUMBER) | ECAD_BY_NUMBER);
			if (in->bad)
				break;
			if (name < 0 || !ecad_cell_begin(l, (uint32_t)name))
				o->err = ECAD_ERR_MEMORY;
			o->in_cell = 1;
			o->known = 0;
			o->relative = 0;
			o->px = o->py = o->gx = o->gy = o->tx = o->ty = 0;
			break;
		case 15:
		case 16:
			o->relative = record == 16;
			break;
		case 17:
		case 18:
		{
			EcadRef r;
			memset(&r, 0, sizeof(r));
			r.mag = 1;
			r.flip = info & 1;
			if (info & 128)
			{
				if (info & 64)
					o->place_cell = (get32(in) & ~ECAD_BY_NUMBER) | ECAD_BY_NUMBER;
				else
				{
					s = get_string(in, &length);
					name = ecad_name(l, s, length);
					if (name < 0)
						o->err = ECAD_ERR_MEMORY;
					o->place_cell = (uint32_t)name;
				}
				o->known |= K_CELL;
			}
			if (record == 17)
				r.angle = 90 * (info >> 1 & 3);
			else
			{
				if (info & 4)
					r.mag = real_of(in, get(in));
				if (info & 2)
					r.angle = real_of(in, get(in));
			}
			get_place(o, in, info, 32, 16, 8, &o->px, &o->py, &r.rep);
			if (!(o->known & K_CELL))
				in->bad = 1;
			if (in->bad || o->err || !o->in_cell)
				break;
			r.cell = o->place_cell;
			r.x = (double)o->px;
			r.y = (double)o->py;
			if (!ecad_add_ref(l, &r))
				o->err = ECAD_ERR_MEMORY;
			break;
		}
		case 19:
			/* the texts are not drawn */
			if (info & 64)
			{
				if (info & 32)
					get(in);
				else
					get_string(in, &length);
			}
			if (info & 1)
				get(in);
			if (info & 2)
				get(in);
			get_place(o, in, info, 16, 8, 4, &o->tx, &o->ty, &rep);
			break;
		case 20:
			get_layer(o, in, info);
			if (info & 64)
			{
				o->w = bounded(get(in));
				o->known |= K_W;
			}
			if (info & 128)
			{
				o->h = o->w;
				o->known |= K_H;
			}
			else if (info & 32)
			{
				o->h = bounded(get(in));
				o->known |= K_H;
			}
			get_place(o, in, info, 16, 8, 4, &o->gx, &o->gy, &rep);
			xy[0] = xy[1] = xy[3] = xy[6] = 0;
			xy[2] = xy[4] = o->w;
			xy[5] = xy[7] = o->h;
			add(o, in, K_W | K_H, xy, 4, rep);
			break;
		case 21:
		case 22:
		{
			int64_t *moved = NULL;
			size_t n;
			get_layer(o, in, info);
			if (record == 22)
			{
				if (info & 64)
				{
					o->half = bounded(get(in));
					o->known |= K_HALF;
				}
				if (info & 128)
				{
					const uint64_t kind = get(in);
					for (i = 0; i < 2; i++)
					{
						const int k = (int)(kind >> (i ? 0 : 2)) & 3;
						if (!k)
							continue;
						*(i ? &o->end : &o->begin) = k == 1 ? 0 : k == 2 ? o->half : get_signed(in);
						o->known |= i ? K_END : K_BEGIN;
					}
				}
			}
			if (info & 32)
				get_points(o, in, record == 21);
			get_place(o, in, info, 16, 8, 4, &o->gx, &o->gy, &rep);
			if (in->bad || o->err || !(o->known & (record == 21 ? K_POLY : K_PATH)))
			{
				in->bad = 1;
				break;
			}
			n = record == 21 ? o->npoly : o->npath;
			moved = malloc(2 * n * sizeof(int64_t));
			if (!moved)
			{
				o->err = ECAD_ERR_MEMORY;
				break;
			}
			memcpy(moved, record == 21 ? o->poly : o->path, 2 * n * sizeof(int64_t));
			if (record == 21)
				add(o, in, K_POLY, moved, n, rep);
			else
			{
				const uint32_t needs = K_LAYER | K_DATATYPE | K_HALF | K_BEGIN | K_END;
				size_t k;
				for (k = 0; k < n; k++)
				{
					moved[2 * k] += o->gx;
					moved[2 * k + 1] += o->gy;
				}
				name = ecad_layer(l, o->layer, o->datatype);
				if ((o->known & needs) != needs)
					in->bad = 1;
				else if (o->in_cell && (name < 0 || !ecad_add_path(l, (uint32_t)name, moved, n, (double)o->half, (double)o->begin, (double)o->end, 0, rep)))
					o->err = ECAD_ERR_MEMORY;
			}
			free(moved);
			break;
		}
		case 23:
		case 24:
		case 25:
		{
			int64_t a = 0, b = 0, w, h;
			get_layer(o, in, info);
			if (info & 64)
			{
				o->w = bounded(get(in));
				o->known |= K_W;
			}
			if (info & 32)
			{
				o->h = bounded(get(in));
				o->known |= K_H;
			}
			if (record != 25)
				a = get_signed(in);
			if (record != 24)
				b = get_signed(in);
			get_place(o, in, info, 16, 8, 4, &o->gx, &o->gy, &rep);
			w = o->w;
			h = o->h;
			if (info & 128)
			{
				xy[0] = xy[2] = 0;
				xy[1] = a > 0 ? a : 0;
				xy[3] = b < 0 ? h + b : h;
				xy[4] = xy[6] = w;
				xy[5] = b > 0 ? h - b : h;
				xy[7] = a < 0 ? -a : 0;
			}
			else
			{
				xy[1] = xy[3] = h;
				xy[0] = a > 0 ? a : 0;
				xy[2] = b < 0 ? w + b : w;
				xy[5] = xy[7] = 0;
				xy[4] = b > 0 ? w - b : w;
				xy[6] = a < 0 ? -a : 0;
			}
			add(o, in, K_W | K_H, xy, 4, rep);
			break;
		}
		case 26:
			get_layer(o, in, info);
			if (info & 128)
			{
				o->ctrapezoid = get32(in);
				o->known |= K_TRAPEZOID;
			}
			if (info & 64)
			{
				o->w = bounded(get(in));
				o->known |= K_W;
			}
			if (info & 32)
			{
				o->h = bounded(get(in));
				o->known |= K_H;
			}
			get_place(o, in, info, 16, 8, 4, &o->gx, &o->gy, &rep);
			if (o->ctrapezoid > 25 || !(o->known & K_TRAPEZOID))
			{
				in->bad = 1;
				break;
			}
			/* those defined by one of the two give the other */
			if (o->ctrapezoid == 20 || o->ctrapezoid == 21)
			{
				o->w = 2 * o->h;
				o->known |= o->known & K_H ? K_W : 0;
			}
			else if (o->ctrapezoid >= 16 && o->ctrapezoid != 24)
			{
				o->h = o->ctrapezoid == 22 || o->ctrapezoid == 23 ? 2 * o->w : o->w;
				o->known |= o->known & K_W ? K_H : 0;
			}
			for (i = 0; i < 4; i++)
			{
				const signed char *t = ctrapezoids[o->ctrapezoid][i];
				xy[2 * i] = (t[0] ? t[0] * o->w : 0) + (t[1] ? t[1] * o->h : 0);
				xy[2 * i + 1] = (t[2] ? t[2] * o->w : 0) + (t[3] ? t[3] * o->h : 0);
			}
			i = o->ctrapezoid >= 16 && o->ctrapezoid < 24 ? 3 : 4;
			add(o, in, K_W | K_H, xy, (size_t)i, rep);
			break;
		case 27:
			get_layer(o, in, info);
			if (info & 32)
			{
				o->radius = bounded(get(in));
				o->known |= K_RADIUS;
			}
			get_place(o, in, info, 16, 8, 4, &o->gx, &o->gy, &rep);
			for (i = 0; i < 64; i++)
			{
				xy[2 * i] = ecad_round((double)o->radius * cos(i * 3.14159265358979323846 / 32));
				xy[2 * i + 1] = ecad_round((double)o->radius * sin(i * 3.14159265358979323846 / 32));
			}
			add(o, in, K_RADIUS, xy, 64, rep);
			break;
		case 28:
			skip_property(in);
			break;
		case 29:
			break;
		case 30:
		case 31:
			get(in);
			get_string(in, &length);
			if (record == 31)
				get(in);
			break;
		case 32:
			get(in);
			get_string(in, &length);
			break;
		case 33:
			if (in->p == in->end)
				break;
			info = *in->p++;
			get(in);
			get_layer(o, in, info);
			get_string(in, &length);
			get_place(o, in, info, 16, 8, 4, &o->gx, &o->gy, &rep);
			break;
		case 34:
		{
			const uint64_t kind = get(in), whole = get(in), packed = get(in);
			unsigned char *block;
			In inner;
			size_t n = 0;
			if (in->bad || in_block || kind || packed > (uint64_t)(in->end - in->p) || whole > MAX_BLOCK)
			{
				in->bad = 1;
				break;
			}
			block = whole ? ecad_inflate(in->p, (size_t)packed, 0, (size_t)whole, &n) : NULL;
			if (whole && !block)
			{
				in->bad = 1;
				break;
			}
			in->p += packed;
			inner.p = block;
			inner.end = block + n;
			inner.bad = 0;
			if (block)
				read_records(o, &inner, 1);
			free(block);
			if (inner.bad)
				in->bad = 1;
			break;
		}
		default:
			in->bad = 1;
			break;
		}
	}
}

int ecad_read_oasis(EcadLayout *l, const unsigned char *data, size_t size)
{
	Oasis o;
	In in;
	if (size < 14 || memcmp(data, "%SEMI-OASIS\r\n", 13))
		return ECAD_ERR_BITSTREAM;
	memset(&o, 0, sizeof(o));
	o.l = l;
	in.p = data + 13;
	in.end = data + size;
	in.bad = 0;
	read_records(&o, &in, 0);
	free(o.poly);
	free(o.path);
	if (o.err)
		return o.err;
	/* cut short: what is there is drawn */
	return in.bad && !l->npoly ? ECAD_ERR_BITSTREAM : ECAD_OK;
}
