/*
 *  Printed circuit boards: one layer as Gerber (RS-274X, X2, X3), or the holes to
 *  drill as Excellon - see ecad.h.
 *
 *  A Gerber file moves a tool of a given outline, the aperture, that lights the
 *  film or wipes what is there. The film is drawn in black and white, several times
 *  finer than the picture, so that what is wiped is wiped to the edge.
 */

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "ecad.h"

#define PI 3.14159265358979323846
#define INCH 25.4
#define MOST_OBJECTS 8000000u
#define MOST_SAMPLES 40000000.0
#define MOST_WORK 3e10                /* samples written, then the rest is left out */
#define MOST_VALUES 20000            /* of one aperture */

typedef struct { size_t first, n; } Span;    /* points, or contours */

typedef struct
{
	Span contours;                   /* filled together: a point inside of two is outside */
	int dark;
} Shape;

typedef struct
{
	int number, defined;
	Span shapes;
	int wipes;                       /* one of its shapes takes away from the others */
	Span hull;                       /* what a stroke pushes along */
	int block;                       /* + 1: made of objects */
	double box[4];
} Aperture;

typedef enum { FLASH = 0, STROKE, REGION } Kind;

typedef struct
{
	unsigned char kind, dark;
	unsigned int what;               /* an aperture, or a contour */
	float a[4];                      /* turned, mirrored, scaled */
	double x, y, x1, y1;
} Object;

typedef struct
{
	Object *o;
	size_t n, room;
} List;

typedef struct
{
	char *name;
	size_t name_n;
	const char *body;
	size_t body_n;
} Macro;

typedef struct
{
	const char *p, *end, *ext;
	double *pt;            size_t npt, cpt;       /* x, y */
	Span *contour;         size_t ncontour, ccontour;
	Shape *shape;          size_t nshape, cshape;
	Aperture *ap;          size_t nap, cap;
	Macro *macro;          size_t nmacro, cmacro;
	List list;                                    /* what is being filled */
	struct { List outer; int number; } open[8];   /* blocks inside of one another */
	int nopen;
	List *block;           size_t nblock, cblock;
	int memory, partial, over;

	/* the state of the machine */
	int trailing, incremental, digits[2][2];
	double unit;                                  /* in millimetres */
	double x, y;
	int mode, quadrants, region,         /* quadrants: arcs of more than a quarter, -1 not said */
	    negative, op, tool, dark;
	int mirror_x, mirror_y;
	double turn, scale;
	size_t region_from;                           /* first point of the contour being drawn */
	size_t repeat_from;
	int nx, ny;
	double dx, dy;
	int role;                                     /* 1 copper, 2 mask, 3 legend, 4 paste, 5 other, 6 holes */
} Board;

static void board_init(Board *b, const unsigned char *data, size_t size)
{
	memset(b, 0, sizeof(*b));
	b->p = (const char *)data;
	b->end = b->p + size;
	b->digits[0][0] = b->digits[1][0] = 2;
	b->digits[0][1] = b->digits[1][1] = 4;
	b->unit = INCH;
	b->mode = 1;
	b->quadrants = -1;
	b->op = 2;
	b->tool = -1;
	b->dark = 1;
	b->scale = 1;
	b->nx = b->ny = 1;
}

static void board_free(Board *b)
{
	size_t i;
	int k;
	for (i = 0; i < b->nblock; i++)
		free(b->block[i].o);
	for (k = 0; k < b->nopen; k++)
		free(b->open[k].outer.o);
	free(b->block);
	free(b->list.o);
	free(b->pt);
	free(b->contour);
	free(b->shape);
	free(b->ap);
	free(b->macro);
}

/* ---- outlines ---- */

static void point(Board *b, double x, double y)
{
	if (!ecad_grow(&b->pt, &b->cpt, b->npt, 1, 2 * sizeof(double)))
	{
		b->memory = 1;
		return;
	}
	b->pt[2 * b->npt] = x;
	b->pt[2 * b->npt++ + 1] = y;
}

static void close_contour(Board *b, size_t from)
{
	if (!ecad_grow(&b->contour, &b->ccontour, b->ncontour, 1, sizeof(Span)))
	{
		b->memory = 1;
		return;
	}
	b->contour[b->ncontour].first = from;
	b->contour[b->ncontour++].n = b->npt - from;
}

static void close_shape(Board *b, size_t from, int dark)
{
	if (!ecad_grow(&b->shape, &b->cshape, b->nshape, 1, sizeof(Shape)))
	{
		b->memory = 1;
		return;
	}
	b->shape[b->nshape].contours.first = from;
	b->shape[b->nshape].contours.n = b->ncontour - from;
	b->shape[b->nshape++].dark = dark;
}

static int steps_of(double radius, double sweep)
{
	const double r = fabs(radius), s = r > .004 ? 2 * acos(1 - .002 / r) : 1;
	const double n = ceil(fabs(sweep) / (s < .1 ? s < .01 ? .01 : s : .1));
	return n < 1 ? 1 : (int)n;
}

static void circle(Board *b, double x, double y, double r)
{
	const size_t from = b->npt;
	const int n = steps_of(r, 2 * PI);
	int i;
	for (i = 0; i < n; i++)
		point(b, x + r * cos(2 * PI * i / n), y + r * sin(2 * PI * i / n));
	close_contour(b, from);
}

static void arc(Board *b, double x, double y, double r, double from, double to)
{
	const int n = steps_of(r, to - from);
	int i;
	for (i = 0; i <= n; i++)
		point(b, x + r * cos(from + (to - from) * i / n), y + r * sin(from + (to - from) * i / n));
}

static void box(Board *b, double x0, double y0, double x1, double y1)
{
	const size_t from = b->npt;
	point(b, x0, y0);
	point(b, x1, y0);
	point(b, x1, y1);
	point(b, x0, y1);
	close_contour(b, from);
}

/* Turns the points from the given one on, around 0,0. */
static void turn(Board *b, size_t from, double degrees)
{
	const double c = cos(degrees * PI / 180), s = sin(degrees * PI / 180);
	if (!degrees)
		return;
	for (; from < b->npt; from++)
	{
		double *p = b->pt + 2 * from;
		const double x = p[0];
		p[0] = c * x - s * p[1];
		p[1] = s * x + c * p[1];
	}
}

static Aperture *aperture(Board *b, int number)
{
	size_t i;
	for (i = b->nap; i--;)
		if (b->ap[i].number == number)
			return &b->ap[i];
	return NULL;
}

static Aperture *new_aperture(Board *b, int number)
{
	Aperture *a;
	if (!ecad_grow(&b->ap, &b->cap, b->nap, 1, sizeof(Aperture)))
	{
		b->memory = 1;
		return NULL;
	}
	a = &b->ap[b->nap++];
	memset(a, 0, sizeof(*a));
	a->number = number;
	a->defined = 1;
	a->shapes.first = b->nshape;
	return a;
}

static int by_place(const void *a, const void *b)
{
	const double *p = a, *q = b;
	return p[0] < q[0] ? -1 : p[0] > q[0] ? 1 : p[1] < q[1] ? -1 : p[1] > q[1];
}

/* The convex hull of points, which are put in order; out has room for n + 1. */
static size_t hull(double *p, size_t n, double *out)
{
	size_t i, k = 0, low;
	int pass;
	qsort(p, n, 2 * sizeof(double), by_place);
	for (pass = 0; pass < 2; pass++)
	{
		low = k + 1;
		for (i = 0; i < n; i++)
		{
			const double *q = p + 2 * (pass ? n - 1 - i : i);
			while (k > low && (out[2 * k - 2] - out[2 * k - 4]) * (q[1] - out[2 * k - 3]) - (out[2 * k - 1] - out[2 * k - 3]) * (q[0] - out[2 * k - 4]) <= 0)
				k--;
			out[2 * k] = q[0];
			out[2 * k++ + 1] = q[1];
		}
		k--;                         /* the last one is the first of what follows */
	}
	return k ? k : 1;
}

/* Once its shapes are there. */
static void finish_aperture(Board *b, Aperture *a)
{
	size_t i, j, k, n = 0;
	double *all, *out;
	a->shapes.n = b->nshape - a->shapes.first;
	a->box[0] = a->box[1] = HUGE_VAL;
	a->box[2] = a->box[3] = -HUGE_VAL;
	if (b->memory)
		return;
	for (i = 0; i < a->shapes.n; i++)
	{
		const Shape *s = &b->shape[a->shapes.first + i];
		if (!s->dark)
			a->wipes = 1;
		else
			for (j = 0; j < s->contours.n; j++)
				n += b->contour[s->contours.first + j].n;
	}
	all = malloc((2 * n + 2) * sizeof(double));
	out = malloc((2 * n + 4) * 2 * sizeof(double));
	if (!all || !out)
	{
		free(all);
		free(out);
		b->memory = 1;
		return;
	}
	for (i = n = 0; i < a->shapes.n; i++)
	{
		const Shape *s = &b->shape[a->shapes.first + i];
		for (j = 0; s->dark && j < s->contours.n; j++)
		{
			const Span *c = &b->contour[s->contours.first + j];
			for (k = 0; k < c->n; k++, n++)
			{
				const double *p = b->pt + 2 * (c->first + k);
				all[2 * n] = p[0];
				all[2 * n + 1] = p[1];
				a->box[0] = p[0] < a->box[0] ? p[0] : a->box[0];
				a->box[1] = p[1] < a->box[1] ? p[1] : a->box[1];
				a->box[2] = p[0] > a->box[2] ? p[0] : a->box[2];
				a->box[3] = p[1] > a->box[3] ? p[1] : a->box[3];
			}
		}
	}
	a->hull.first = b->npt;
	if (n)
	{
		n = hull(all, n, out);
		for (i = 0; i < n; i++)
			point(b, out[2 * i], out[2 * i + 1]);
	}
	a->hull.n = b->npt - a->hull.first;
	free(all);
	free(out);
}

static void standard_aperture(Board *b, Aperture *a, char kind, const double *v, int n)
{
	const size_t from = b->ncontour, first = b->npt;
	const double u = b->unit, w = n > 0 ? fabs(v[0]) * u : 0, h = n > 1 ? fabs(v[1]) * u : w;
	int hole = 1;
	switch (kind)
	{
	case 'C':
		circle(b, 0, 0, w / 2);
		break;
	case 'R':
		box(b, -w / 2, -h / 2, w / 2, h / 2);
		hole = 2;
		break;
	case 'O':
	{
		const double r = (w < h ? w : h) / 2, x = w / 2 - r, y = h / 2 - r;
		if (w > h)
		{
			arc(b, x, 0, r, -PI / 2, PI / 2);
			arc(b, -x, 0, r, PI / 2, 3 * PI / 2);
		}
		else
		{
			arc(b, 0, y, r, 0, PI);
			arc(b, 0, -y, r, PI, 2 * PI);
		}
		close_contour(b, first);
		hole = 2;
		break;
	}
	case 'P':
	{
		int i, k = n > 1 && v[1] >= 3 && v[1] <= 100 ? (int)v[1] : 3;
		for (i = 0; i < k; i++)
			point(b, w / 2 * cos(2 * PI * i / k), w / 2 * sin(2 * PI * i / k));
		if (n > 2)
			turn(b, first, v[2]);
		close_contour(b, first);
		hole = 3;
		break;
	}
	}
	if (n > hole && v[hole] > 0)
	{
		if (n > hole + 1 && v[hole + 1] > 0)     /* a slot, in old files */
			box(b, -v[hole] * u / 2, -v[hole + 1] * u / 2, v[hole] * u / 2, v[hole + 1] * u / 2);
		else
			circle(b, 0, 0, v[hole] * u / 2);
	}
	close_shape(b, from, 1);
	finish_aperture(b, a);
}

/* ---- apertures that are programs ---- */

typedef struct
{
	const char *p, *end;
	double *v;                       /* $1 and on */
	int nv, depth;
} Sum;

static double sum(Sum *s);

/* The next character that counts, 0 at the end. */
static char next(Sum *s)
{
	while (s->p < s->end && (unsigned char)*s->p <= ' ')
		s->p++;
	return s->p < s->end ? *s->p : 0;
}

static double atom(Sum *s)
{
	double v = 0;
	int minus = 0;
	while (next(s) == '-' || next(s) == '+')
		minus ^= *s->p++ == '-';
	if (s->p == s->end)
		return 0;
	if (*s->p == '(')
	{
		s->p++;
		if (++s->depth < 40)
			v = sum(s);
		s->depth--;
		if (next(s) == ')')
			s->p++;
	}
	else if (*s->p == '$')
	{
		int k = 0;
		for (s->p++; s->p < s->end && *s->p >= '0' && *s->p <= '9'; s->p++)
			k = k < 100000 ? k * 10 + *s->p - '0' : k;
		v = k > 0 && k <= s->nv ? s->v[k - 1] : 0;
	}
	else
	{
		double part = 1;
		for (; s->p < s->end && *s->p >= '0' && *s->p <= '9'; s->p++)
			v = v * 10 + (*s->p - '0');
		if (s->p < s->end && *s->p == '.')
			for (s->p++; s->p < s->end && *s->p >= '0' && *s->p <= '9'; s->p++)
				v += (*s->p - '0') * (part /= 10);
	}
	return minus ? -v : v;
}

static double product(Sum *s)
{
	double v = atom(s);
	while (next(s) == 'x' || next(s) == 'X' || next(s) == '/')
	{
		const char op = *s->p++;
		const double w = atom(s);
		v = op != '/' ? v * w : w ? v / w : 0;
	}
	return v;
}

static double sum(Sum *s)
{
	double v = product(s);
	while (next(s) == '+' || next(s) == '-')
		v = *s->p++ == '+' ? v + product(s) : v - product(s);
	return v;
}

static void primitive(Board *b, const double *v, int n)
{
	const size_t from = b->ncontour, first = b->npt;
	const double u = b->unit;
	const int kind = v[0] > 0 && v[0] < 100 ? (int)v[0] : 0;
	double w[12];
	int i, dark = 1;
	for (i = 0; i < 12; i++)
		w[i] = i < n ? v[i] : 0;
	if (kind != 6 && kind != 7)
		dark = w[1] != 0;
	switch (kind)
	{
	case 1:
		circle(b, w[3] * u, w[4] * u, fabs(w[2]) * u / 2);
		turn(b, first, w[5]);
		break;
	case 2:
	case 20:
	{
		const double x = (w[5] - w[3]) * u, y = (w[6] - w[4]) * u, l = sqrt(x * x + y * y);
		const double a = l > 0 ? -y / l * w[2] * u / 2 : 0, c = l > 0 ? x / l * w[2] * u / 2 : 0;
		point(b, w[3] * u + a, w[4] * u + c);
		point(b, w[5] * u + a, w[6] * u + c);
		point(b, w[5] * u - a, w[6] * u - c);
		point(b, w[3] * u - a, w[4] * u - c);
		close_contour(b, first);
		turn(b, first, w[7]);
		break;
	}
	case 21:
		box(b, (w[4] - w[2] / 2) * u, (w[5] - w[3] / 2) * u, (w[4] + w[2] / 2) * u, (w[5] + w[3] / 2) * u);
		turn(b, first, w[6]);
		break;
	case 22:
		box(b, w[4] * u, w[5] * u, (w[4] + w[2]) * u, (w[5] + w[3]) * u);
		turn(b, first, w[6]);
		break;
	case 4:
	{
		const int k = w[2] > 0 && w[2] < MOST_VALUES ? (int)w[2] : 0;
		for (i = 0; i <= k && 4 + 2 * i < n; i++)
			point(b, v[3 + 2 * i] * u, v[4 + 2 * i] * u);
		close_contour(b, first);
		if (5 + 2 * k < n)
			turn(b, first, v[5 + 2 * k]);
		break;
	}
	case 5:
	{
		const int k = w[2] >= 3 && w[2] <= 100 ? (int)w[2] : 3;
		for (i = 0; i < k; i++)
			point(b, (w[3] + w[5] / 2 * cos(2 * PI * i / k)) * u, (w[4] + w[5] / 2 * sin(2 * PI * i / k)) * u);
		close_contour(b, first);
		turn(b, first, w[6]);
		break;
	}
	case 6:
	{
		/* circles around one another, and a cross: a target */
		double r = w[3] / 2;
		for (i = 0; i < w[6] && i < 100 && r > 0; i++)
		{
			const size_t ring = b->ncontour;
			circle(b, w[1] * u, w[2] * u, r * u);
			if (r > w[4])
				circle(b, w[1] * u, w[2] * u, (r - w[4]) * u);
			close_shape(b, ring, 1);
			if (!(w[4] + w[5] > 0))
				break;
			r -= w[4] + w[5];
		}
		for (i = 0; i < 2; i++)
		{
			const size_t bar = b->ncontour;
			const double x = w[i ? 7 : 8] / 2, y = w[i ? 8 : 7] / 2;
			box(b, (w[1] - x) * u, (w[2] - y) * u, (w[1] + x) * u, (w[2] + y) * u);
			close_shape(b, bar, 1);
		}
		turn(b, first, w[9]);
		return;
	}
	case 7:
	{
		/* a ring cut by a cross: a pad that lets the heat stay */
		const double out = w[3] / 2, in = w[4] / 2, g = fabs(w[5]) / 2;
		if (!(out > g * 1.4142135623731) || in >= out)
			return;
		for (i = 0; i < 4; i++)
		{
			const size_t quarter = b->ncontour, p = b->npt;
			const double a = asin(g / out);
			size_t k;
			arc(b, 0, 0, out * u, a, PI / 2 - a);
			if (in > g * 1.4142135623731)
			{
				const double c = asin(g / in);
				arc(b, 0, 0, in * u, PI / 2 - c, c);
			}
			else
				point(b, g * u, g * u);
			turn(b, p, 90 * i);
			for (k = p; k < b->npt; k++)
			{
				b->pt[2 * k] += w[1] * u;
				b->pt[2 * k + 1] += w[2] * u;
			}
			turn(b, p, w[6]);
			close_contour(b, p);
			close_shape(b, quarter, 1);
		}
		return;
	}
	default:
		return;
	}
	close_shape(b, from, dark);
}

static void run_macro(Board *b, Aperture *a, const Macro *m, const double *given, int n)
{
	double *v = calloc(2 * MOST_VALUES, sizeof(double)), *w = v + MOST_VALUES;
	const char *p = m->body, *end = m->body + m->body_n;
	if (!v)
	{
		b->memory = 1;
		return;
	}
	memcpy(v, given, (size_t)n * sizeof(double));
	while (p < end && !b->memory)
	{
		const char *stop = memchr(p, '*', (size_t)(end - p));
		Sum s;
		int k = 0;
		if (!stop)
			stop = end;
		while (p < stop && (unsigned char)*p <= ' ')
			p++;
		s.p = p;
		s.end = stop;
		s.v = v;
		s.nv = MOST_VALUES;
		s.depth = 0;
		if (p < stop && *p == '$')
		{
			for (s.p++; s.p < stop && *s.p >= '0' && *s.p <= '9'; s.p++)
				k = k < MOST_VALUES ? k * 10 + *s.p - '0' : k;
			if (next(&s) == '=' && k > 0 && k <= MOST_VALUES)
			{
				s.p++;
				v[k - 1] = sum(&s);
			}
		}
		else if (p < stop && *p != '0')
		{
			while (s.p < stop && k < MOST_VALUES)
			{
				w[k++] = sum(&s);
				while (s.p < stop && *s.p != ',')
					s.p++;
				if (s.p < stop)
					s.p++;
			}
			if (k)
				primitive(b, w, k);
		}
		p = stop + 1;
	}
	free(v);
	finish_aperture(b, a);
}

/* ---- the objects ---- */

static Object *new_object(Board *b, List *l)
{
	if (l->n >= MOST_OBJECTS)
	{
		b->partial = 1;
		return NULL;
	}
	if (!ecad_grow(&l->o, &l->room, l->n, 1, sizeof(Object)))
	{
		b->memory = 1;
		return NULL;
	}
	return &l->o[l->n++];
}

static void add_object(Board *b, Kind kind, unsigned int what, double x, double y, double x1, double y1)
{
	Object *o = new_object(b, &b->list);
	const double c = cos(b->turn * PI / 180) * b->scale, s = sin(b->turn * PI / 180) * b->scale;
	if (!o)
		return;
	o->kind = (unsigned char)kind;
	o->dark = (unsigned char)b->dark;
	o->what = what;
	o->x = x;
	o->y = y;
	o->x1 = x1;
	o->y1 = y1;
	if (kind == REGION)
	{
		o->a[0] = o->a[3] = 1;
		o->a[1] = o->a[2] = 0;
		return;
	}
	/* mirrored first, then turned */
	o->a[0] = (float)(b->mirror_x ? -c : c);
	o->a[1] = (float)(b->mirror_y ? s : -s);
	o->a[2] = (float)(b->mirror_x ? -s : s);
	o->a[3] = (float)(b->mirror_y ? -c : c);
}

static void flash(Board *b, double x, double y)
{
	const Aperture *a = aperture(b, b->tool);
	size_t i;
	double c, s, m[4];
	const List *in;
	if (!a)
		return;
	if (!a->block)
	{
		add_object(b, FLASH, (unsigned int)(a - b->ap), x, y, x, y);
		return;
	}
	/* a block: a copy of all of its objects */
	c = cos(b->turn * PI / 180) * b->scale;
	s = sin(b->turn * PI / 180) * b->scale;
	m[0] = b->mirror_x ? -c : c;
	m[1] = b->mirror_y ? s : -s;
	m[2] = b->mirror_x ? -s : s;
	m[3] = b->mirror_y ? -c : c;
	in = &b->block[a->block - 1];
	for (i = 0; i < in->n; i++)
	{
		const Object f = in->o[i];
		Object *o = new_object(b, &b->list);
		if (!o)
			return;
		*o = f;
		o->dark = b->dark ? f.dark : !f.dark;
		o->a[0] = (float)(m[0] * f.a[0] + m[1] * f.a[2]);
		o->a[1] = (float)(m[0] * f.a[1] + m[1] * f.a[3]);
		o->a[2] = (float)(m[2] * f.a[0] + m[3] * f.a[2]);
		o->a[3] = (float)(m[2] * f.a[1] + m[3] * f.a[3]);
		o->x = x + m[0] * f.x + m[1] * f.y;
		o->y = y + m[2] * f.x + m[3] * f.y;
		o->x1 = x + m[0] * f.x1 + m[1] * f.y1;
		o->y1 = y + m[2] * f.x1 + m[3] * f.y1;
	}
}

static void end_repeat(Board *b)
{
	const size_t n = b->list.n;
	size_t k;
	int i, j;
	if (b->nx * (double)b->ny > 1 && n > b->repeat_from && !b->nopen)
		for (i = 0; i < b->nx; i++)
			for (j = 0; j < b->ny; j++)
				for (k = b->repeat_from; (i || j) && k < n; k++)
				{
					Object *o = new_object(b, &b->list);
					if (!o)
						return;
					*o = b->list.o[k];
					o->x += i * b->dx;
					o->x1 += i * b->dx;
					o->y += j * b->dy;
					o->y1 += j * b->dy;
				}
	b->nx = b->ny = 1;
	b->repeat_from = b->list.n;
}

/* ---- the drawing ---- */

typedef struct
{
	int w, h;
	unsigned char *px;
	double k, x, y;                  /* px = x + k X, y - k Y */
} Film;

typedef struct
{
	struct { int y; float x; } *hit;
	size_t nhit, chit;
	size_t *row, crow;
	float *sorted;
	size_t csorted;
	double *pt;
	size_t npt, cpt;
	size_t *end;                     /* after the last point of each contour */
	size_t nend, cend;
	double work;
	int memory;
} Filler;

static void filler_free(Filler *f)
{
	free(f->hit);
	free(f->row);
	free(f->sorted);
	free(f->pt);
	free(f->end);
}

static void put(Filler *f, const Film *film, double x, double y)
{
	if (!ecad_grow(&f->pt, &f->cpt, f->npt, 1, 2 * sizeof(double)))
	{
		f->memory = 1;
		return;
	}
	x = film->x + film->k * x;
	y = film->y - film->k * y;
	/* far out of the picture is as good as further */
	f->pt[2 * f->npt] = x > -1e8 ? x < 1e8 ? x : 1e8 : -1e8;
	f->pt[2 * f->npt++ + 1] = y > -1e8 ? y < 1e8 ? y : 1e8 : -1e8;
}

static void put_end(Filler *f)
{
	if (!ecad_grow(&f->end, &f->cend, f->nend, 1, sizeof(size_t)))
	{
		f->memory = 1;
		return;
	}
	f->end[f->nend++] = f->npt;
}

static int by_x(const void *a, const void *b)
{
	const float p = *(const float *)a, q = *(const float *)b;
	return p < q ? -1 : p > q;
}

/* Fills what is between the contours that were put, by the centres of the
 * samples; a row where they are too thin for that gets one all the same. */
static void fill(Filler *f, Film *film, unsigned char value)
{
	size_t i = 0, k, c, total;
	double low = HUGE_VAL, high = -HUGE_VAL;
	int y0, y1, y;
	for (i = 0; i < f->npt; i++)
	{
		low = f->pt[2 * i + 1] < low ? f->pt[2 * i + 1] : low;
		high = f->pt[2 * i + 1] > high ? f->pt[2 * i + 1] : high;
	}
	if (f->memory || !f->npt || !(high >= 0) || !(low < film->h))
		goto done;
	y0 = low < 0 ? 0 : (int)low;
	y1 = high >= film->h ? film->h - 1 : (int)high;
	f->nhit = 0;
	f->work += 100 + 30.0 * f->npt;
	for (c = i = 0; c < f->nend; c++)
	{
		const size_t from = i, to = f->end[c];
		for (; i < to; i++)
		{
			const double *p = f->pt + 2 * i, *q = f->pt + 2 * (i + 1 < to ? i + 1 : from);
			double a = p[1] < q[1] ? p[1] : q[1], b = p[1] < q[1] ? q[1] : p[1], slope;
			int u, v;
			if (a == b)
				continue;
			u = a < 0 ? 0 : (int)ceil(a - .5);
			v = b > film->h ? film->h : (int)ceil(b - .5);
			if (u >= v)
				continue;
			if (!ecad_grow(&f->hit, &f->chit, f->nhit, (size_t)(v - u), sizeof(*f->hit)))
			{
				f->memory = 1;
				goto done;
			}
			slope = (q[0] - p[0]) / (q[1] - p[1]);
			for (y = u; y < v; y++)
			{
				f->hit[f->nhit].y = y;
				f->hit[f->nhit++].x = (float)(p[0] + (y + .5 - p[1]) * slope);
			}
			f->work += 30.0 * (v - u);
		}
	}
	if (!f->nhit)
	{
		/* thinner than a sample */
		double left = f->pt[0], right = left;
		int x;
		for (i = 1; i < f->npt; i++)
		{
			left = f->pt[2 * i] < left ? f->pt[2 * i] : left;
			right = f->pt[2 * i] > right ? f->pt[2 * i] : right;
		}
		if (right > left && high > low)
			for (x = left < 0 ? 0 : (int)left; x <= right && x < film->w; x++)
				film->px[(size_t)y0 * film->w + x] = value;
		goto done;
	}
	if (!ecad_grow(&f->row, &f->crow, 0, (size_t)(y1 - y0) + 3, sizeof(size_t)) || !ecad_grow(&f->sorted, &f->csorted, 0, f->nhit, sizeof(float)))
	{
		f->memory = 1;
		goto done;
	}
	memset(f->row, 0, ((size_t)(y1 - y0) + 3) * sizeof(size_t));
	for (i = 0; i < f->nhit; i++)
		f->row[f->hit[i].y - y0 + 1]++;
	for (i = total = 0; i <= (size_t)(y1 - y0) + 1; i++)
	{
		total += f->row[i];
		f->row[i] = total;
	}
	for (i = 0; i < f->nhit; i++)
		f->sorted[f->row[f->hit[i].y - y0]++] = f->hit[i].x;
	for (y = y0, i = 0; y <= y1; y++)
	{
		const size_t to = f->row[y - y0];
		float *s = f->sorted + i;
		const size_t n = to - i;
		if (n == 2)
		{
			if (s[0] > s[1])
			{
				const float t = s[0];
				s[0] = s[1];
				s[1] = t;
			}
		}
		else if (n > 2)
			qsort(s, n, sizeof(float), by_x);
		for (k = 0; k + 1 < n; k += 2)
		{
			int a = s[k] < 0 ? 0 : (int)ceilf(s[k] - .5f), b = s[k + 1] > film->w ? film->w : (int)ceilf(s[k + 1] - .5f);
			if (a >= b && s[k + 1] > s[k] && s[k] >= 0 && s[k] < film->w)
			{
				a = (int)s[k];
				b = a + 1;
			}
			if (a >= 0 && b <= film->w && a < b)
			{
				memset(film->px + (size_t)y * film->w + a, value, (size_t)(b - a));
				f->work += b - a;
			}
		}
		i = to;
	}
done:
	f->npt = f->nend = 0;
}

static void draw_shape(const Board *b, Filler *f, Film *film, const Object *o, const Shape *s, unsigned char value)
{
	size_t j, k;
	for (j = 0; j < s->contours.n; j++)
	{
		const Span *c = &b->contour[s->contours.first + j];
		for (k = 0; k < c->n; k++)
		{
			const double *p = b->pt + 2 * (c->first + k);
			put(f, film, o->x + o->a[0] * p[0] + o->a[1] * p[1], o->y + o->a[2] * p[0] + o->a[3] * p[1]);
		}
		put_end(f);
	}
	fill(f, film, value);
}

/* thin is the least width of a line, in samples */
static void draw_object(const Board *b, Filler *f, Film *film, Film *spare, const Object *o, int thin)
{
	const Aperture *a = &b->ap[o->kind == REGION ? 0 : o->what];
	size_t i;
	if (o->kind == REGION)
	{
		const Span *c = &b->contour[o->what];
		for (i = 0; i < c->n; i++)
		{
			const double *p = b->pt + 2 * (c->first + i);
			put(f, film, o->x + o->a[0] * p[0] + o->a[1] * p[1], o->y + o->a[2] * p[0] + o->a[3] * p[1]);
		}
		put_end(f);
		fill(f, film, o->dark);
	}
	else if (o->kind == STROKE)
	{
		size_t n = a->hull.n;
		const double size = (a->box[2] - a->box[0] > a->box[3] - a->box[1] ? a->box[2] - a->box[0] : a->box[3] - a->box[1]) * sqrt(fabs((double)o->a[0] * o->a[3] - (double)o->a[1] * o->a[2]));
		double *all, *out;
		if (!n)
			return;
		if (size * film->k < thin)
			n = 8;                   /* a line without a width, as in many outlines */
		all = malloc((8 * n + 4) * sizeof(double));
		if (!all)
		{
			f->memory = 1;
			return;
		}
		out = all + 4 * n;
		for (i = 0; i < n; i++)
		{
			const double *p = b->pt + 2 * (a->hull.first + i), r = thin / film->k / 2;
			const double x = n == 8 && size * film->k < thin ? r * cos(i * PI / 4) : o->a[0] * p[0] + o->a[1] * p[1];
			const double y = n == 8 && size * film->k < thin ? r * sin(i * PI / 4) : o->a[2] * p[0] + o->a[3] * p[1];
			all[4 * i] = o->x + x;
			all[4 * i + 1] = o->y + y;
			all[4 * i + 2] = o->x1 + x;
			all[4 * i + 3] = o->y1 + y;
		}
		i = hull(all, 2 * n, out);
		while (i--)
			put(f, film, out[2 * i], out[2 * i + 1]);
		put_end(f);
		fill(f, film, o->dark);
		free(all);
	}
	else if (!a->wipes)
		for (i = 0; i < a->shapes.n; i++)
			draw_shape(b, f, film, o, &b->shape[a->shapes.first + i], o->dark);
	else
	{
		/* what it wipes is only its own: it is drawn apart */
		double x0 = HUGE_VAL, y0 = HUGE_VAL, x1 = -HUGE_VAL, y1 = -HUGE_VAL;
		int u, v, w, h, x;
		for (i = 0; i < 4; i++)
		{
			const double p = a->box[i & 1 ? 2 : 0], q = a->box[i & 2 ? 3 : 1];
			const double r = film->x + film->k * (o->x + o->a[0] * p + o->a[1] * q), s = film->y - film->k * (o->y + o->a[2] * p + o->a[3] * q);
			x0 = r < x0 ? r : x0;
			x1 = r > x1 ? r : x1;
			y0 = s < y0 ? s : y0;
			y1 = s > y1 ? s : y1;
		}
		if (!(x1 >= 0 && y1 >= 0 && x0 < film->w && y0 < film->h))
			return;
		u = x0 < 1 ? 0 : (int)x0 - 1;
		v = y0 < 1 ? 0 : (int)y0 - 1;
		w = x1 + 2 > film->w ? film->w : (int)x1 + 2;
		h = y1 + 2 > film->h ? film->h : (int)y1 + 2;
		if (!spare->px)
		{
			*spare = *film;
			spare->px = malloc((size_t)film->w * film->h);
			if (!spare->px)
			{
				f->memory = 1;
				return;
			}
		}
		f->work += 3.0 * (w - u) * (h - v);
		for (; v < h && w > u; v++)
			memset(spare->px + (size_t)v * film->w + u, 0, (size_t)(w - u));
		for (i = 0; i < a->shapes.n; i++)
			draw_shape(b, f, spare, o, &b->shape[a->shapes.first + i], (unsigned char)b->shape[a->shapes.first + i].dark);
		for (v = y0 < 1 ? 0 : (int)y0 - 1; v < h; v++)
			for (x = u; x < w; x++)
				if (spare->px[(size_t)v * film->w + x])
					film->px[(size_t)v * film->w + x] = o->dark;
	}
}

static void extent_add(double *e, double x, double y)
{
	if (!(fabs(x) < 1e7 && fabs(y) < 1e7))
		return;
	e[0] = x < e[0] ? x : e[0];
	e[1] = y < e[1] ? y : e[1];
	e[2] = x > e[2] ? x : e[2];
	e[3] = y > e[3] ? y : e[3];
}

static int role_of(const char *ext)
{
	static const struct { const char *ext; int role; } known[] = {
		{"gtl", 1}, {"gbl", 1}, {"gts", 2}, {"gto", 3}, {"gbo", 3}, {"gtp", 4}, {"gbp", 4}, {"gko", 5}, {"gm1", 5}, {"drl", 6}, {"xln", 6}, {"exc", 6}};
	size_t i, k;
	for (i = 0; ext && i < sizeof(known) / sizeof(*known); i++)
	{
		for (k = 0; ext[k] && (ext[k] | 32) == known[i].ext[k]; k++)
			;
		if (!ext[k] && !known[i].ext[k])
			return known[i].role;
	}
	return 1;
}

static int board_draw(Board *b, EcadPicture *pic)
{
	static const unsigned char colors[7][2][3] = {
		/* the board, then what is on it */
		{{255, 255, 255}, {40, 40, 44}}, {{14, 62, 44}, {222, 158, 84}}, {{22, 102, 62}, {224, 190, 112}}, {{22, 102, 62}, {246, 246, 240}},
		{{22, 102, 62}, {176, 182, 190}}, {{255, 255, 255}, {40, 40, 44}}, {{22, 102, 62}, {16, 22, 20}}};
	double e[4] = {HUGE_VAL, HUGE_VAL, -HUGE_VAL, -HUGE_VAL}, bw, bh, k, side;
	const int role = b->role ? b->role : role_of(b->ext);
	Film film, spare;
	Filler f;
	size_t i, j;
	int w, h, s, x, y, err = ECAD_ERR_MEMORY;
	for (i = 0; i < b->list.n; i++)
	{
		const Object *o = &b->list.o[i];
		if (!o->dark && !b->negative)
			continue;
		if (o->kind == REGION)
		{
			const Span *c = &b->contour[o->what];
			for (j = 0; j < c->n; j++)
			{
				const double *p = b->pt + 2 * (c->first + j);
				extent_add(e, o->x + o->a[0] * p[0] + o->a[1] * p[1], o->y + o->a[2] * p[0] + o->a[3] * p[1]);
			}
		}
		else if (b->ap[o->what].box[2] >= b->ap[o->what].box[0])
			for (j = 0; j < 4; j++)
			{
				const double *t = b->ap[o->what].box, p = t[j & 1 ? 2 : 0], q = t[j & 2 ? 3 : 1];
				const double u = o->a[0] * p + o->a[1] * q, v = o->a[2] * p + o->a[3] * q;
				extent_add(e, o->x + u, o->y + v);
				if (o->kind == STROKE)
					extent_add(e, o->x1 + u, o->y1 + v);
			}
	}
	bw = e[2] - e[0];
	bh = e[3] - e[1];
	side = bw > bh ? bw : bh;
	if (!(side > 0))
		return ECAD_ERR_EMPTY;
	k = (ECAD_SIDE - 2 * ECAD_MARGIN) / side;
	w = (int)ceil(bw * k + 2 * ECAD_MARGIN - 1e-6);
	h = (int)ceil(bh * k + 2 * ECAD_MARGIN - 1e-6);
	w = w < ECAD_LEAST_SIDE ? ECAD_LEAST_SIDE : w > ECAD_SIDE ? ECAD_SIDE : w;
	h = h < ECAD_LEAST_SIDE ? ECAD_LEAST_SIDE : h > ECAD_SIDE ? ECAD_SIDE : h;
	for (s = 5; s > 2 && (double)w * h * s * s > MOST_SAMPLES; s--)
		;
	memset(&f, 0, sizeof(f));
	memset(&spare, 0, sizeof(spare));
	film.w = w * s;
	film.h = h * s;
	film.k = k * s;
	film.x = film.w / 2.0 - film.k * (e[0] + e[2]) / 2;
	film.y = film.h / 2.0 + film.k * (e[1] + e[3]) / 2;
	film.px = calloc((size_t)film.w * film.h, 1);
	pic->rgb = malloc((size_t)w * h * 3);
	if (!film.px || !pic->rgb)
		goto done;
	for (i = 0; i < b->list.n && !f.memory && f.work < MOST_WORK; i++)
		draw_object(b, &f, &film, &spare, &b->list.o[i], s);
	if (f.memory)
		goto done;
	for (y = 0; y < h; y++)
		for (x = 0; x < w; x++)
		{
			unsigned char *q = pic->rgb + 3 * ((size_t)y * w + x);
			int u, v, n = 0;
			for (v = 0; v < s; v++)
			{
				const unsigned char *p = film.px + ((size_t)(y * s + v)) * film.w + x * s;
				for (u = 0; u < s; u++)
					n += p[u];
			}
			if (b->negative)
				n = s * s - n;
			for (u = 0; u < 3; u++)
				q[u] = (unsigned char)((colors[role][0][u] * (s * s - n) + colors[role][1][u] * n + s * s / 2) / (s * s));
		}
	pic->w = (unsigned int)w;
	pic->h = (unsigned int)h;
	pic->partial = b->partial || i < b->list.n;
	err = ECAD_OK;
done:
	if (err != ECAD_OK)
	{
		free(pic->rgb);
		pic->rgb = NULL;
	}
	free(film.px);
	free(spare.px);
	filler_free(&f);
	return err;
}

/* ---- Gerber ---- */

static int digit(char c) { return c >= '0' && c <= '9'; }

static int integer(const char **p, const char *end)
{
	int v = 0, minus = 0;
	if (*p < end && (**p == '-' || **p == '+'))
		minus = *(*p)++ == '-';
	while (*p < end && digit(**p))
	{
		v = v < 100000000 ? v * 10 + **p - '0' : v;
		++*p;
	}
	return minus ? -v : v;
}

/* A coordinate: a whole number whose zeros at one end may be left out, or, against
 * the rules, one with a decimal point. */
static double coordinate(const char **p, const char *end, int whole, int part, int trailing)
{
	const char *q = *p;
	double v = 0, unit = 1;
	int minus = 0, n = 0, point = 0;
	if (q < end && (*q == '-' || *q == '+'))
		minus = *q++ == '-';
	for (; q < end && (digit(*q) || (*q == '.' && !point)); q++)
	{
		if (*q == '.')
			point = 1;
		else if (n < 30)
		{
			v = v * 10 + (*q - '0');
			n++;
			if (point)
				unit *= 10;
		}
	}
	*p = q;
	if (point)
		v /= unit;
	else
		v *= pow(10, trailing ? whole - n : -part);
	return minus ? -v : v;
}

static double decimal(const char **p, const char *end)
{
	const char *q = *p;
	double v = coordinate(&q, end, 0, 0, 0);
	*p = q;
	return v;
}

static void draw_to(Board *b, double x, double y)
{
	const Aperture *a = aperture(b, b->tool);
	if (b->region)
		point(b, x, y);
	else if (a && !a->block)
		add_object(b, STROKE, (unsigned int)(a - b->ap), b->x, b->y, x, y);
}

/* From where the tool is to x, y, around a centre given from the start. */
static void draw_arc(Board *b, double x, double y, double i, double j)
{
	const int clockwise = b->mode == 2;
	double from = 0, sweep = 0, r = 0, r1, cx = 0, cy = 0;
	const double x0 = b->x, y0 = b->y;
	int k, n;
	/* old files do not say it, and mean the first way of drawing arcs, which has no
	 * signs; where there are some, or a whole turn, it is the other one */
	if (b->quadrants < 0 && (i < 0 || j < 0 || (x == x0 && y == y0)))
		b->quadrants = 1;
	if (b->quadrants > 0)
	{
		cx = x0 + i;
		cy = y0 + j;
		from = atan2(y0 - cy, x0 - cx);
		sweep = atan2(y - cy, x - cx) - from;
		if (clockwise)
			while (sweep >= -1e-9)
				sweep -= 2 * PI;
		else
			while (sweep <= 1e-9)
				sweep += 2 * PI;
		r = sqrt(i * i + j * j);
	}
	else
	{
		/* at most a quarter: of the four centres, the one that suits */
		double best = HUGE_VAL;
		if (x == x0 && y == y0)
		{
			draw_to(b, x, y);
			return;
		}
		for (k = 0; k < 4; k++)
		{
			const double u = x0 + (k & 1 ? -fabs(i) : fabs(i)), v = y0 + (k & 2 ? -fabs(j) : fabs(j));
			const double a = atan2(y0 - v, x0 - u), off = fabs(sqrt((x - u) * (x - u) + (y - v) * (y - v)) - sqrt(i * i + j * j));
			double d = atan2(y - v, x - u) - a;
			if (clockwise)
				while (d > 1e-9)
					d -= 2 * PI;
			else
				while (d < -1e-9)
					d += 2 * PI;
			if (fabs(d) <= PI / 2 + 1e-2 && off < best)
			{
				best = off;
				cx = u;
				cy = v;
				from = a;
				sweep = d;
			}
		}
		if (best == HUGE_VAL)
		{
			draw_to(b, x, y);
			return;
		}
		r = sqrt(i * i + j * j);
	}
	r1 = sqrt((x - cx) * (x - cx) + (y - cy) * (y - cy));
	if (!(r > 0) || !(r < 1e7))
	{
		draw_to(b, x, y);
		return;
	}
	n = steps_of(r, sweep);
	for (k = 1; k <= n; k++)
	{
		const double t = (double)k / n, a = from + sweep * t, s = r + (r1 - r) * t;
		const double u = k == n ? x : cx + s * cos(a), v = k == n ? y : cy + s * sin(a);
		draw_to(b, u, v);
		b->x = u;
		b->y = v;
	}
}

static void end_contour(Board *b)
{
	if (b->npt - b->region_from > 2)
	{
		close_contour(b, b->region_from);
		if (!b->memory)
			add_object(b, REGION, (unsigned int)(b->ncontour - 1), 0, 0, 0, 0);
	}
	else if (b->npt > b->region_from)
		b->npt = b->region_from;
	b->region_from = b->npt;
}

static int starts(const char *p, const char *end, const char *s)
{
	const size_t n = strlen(s);
	return (size_t)(end - p) >= n && !memcmp(p, s, n);
}

/* What the layer is, which the files of today say themselves. */
static void function(Board *b, const char *p, const char *end)
{
	static const struct { const char *name; int role; } known[] = {
		{"Copper", 1}, {"Soldermask", 2}, {"Legend", 3}, {"Paste", 4}, {"Profile", 5}, {"Plated", 6}, {"NonPlated", 6}, {"Mixed", 6}};
	size_t i;
	if (!starts(p, end, "TF.FileFunction,"))
		return;
	for (i = 0; i < sizeof(known) / sizeof(*known); i++)
		if (starts(p + 16, end, known[i].name))
			b->role = known[i].role;
	if (!b->role)
		b->role = 5;
}

/* One word, up to its star. */
static void word(Board *b, const char *p, const char *end)
{
	double x = b->x, y = b->y, i = 0, j = 0, v;
	int moves = 0, op = 0;
	while (p < end && !b->memory)
	{
		const char c = *p++;
		int n;
		switch (c)
		{
		case 'G':
			n = integer(&p, end);
			switch (n)
			{
			case 1:
			case 2:
			case 3:
				b->mode = n;
				break;
			case 4:
				/* a remark, where some files hide what the layer is */
				while (p < end && (*p == ' ' || *p == '#' || *p == '@' || *p == '!'))
					p++;
				function(b, p, end);
				return;
			case 36:
				b->region = 1;
				b->region_from = b->npt;
				break;
			case 37:
				if (b->region)
					end_contour(b);
				b->region = 0;
				break;
			case 70: b->unit = INCH; break;
			case 71: b->unit = 1; break;
			case 74: b->quadrants = 0; break;
			case 75: b->quadrants = 1; break;
			case 90: b->incremental = 0; break;
			case 91: b->incremental = 1; break;
			default: break;
			}
			break;
		case 'X':
		case 'Y':
		case 'I':
		case 'J':
			n = c == 'Y' || c == 'J';
			v = coordinate(&p, end, b->digits[n][0], b->digits[n][1], b->trailing) * b->unit;
			if (c == 'I')
				i = v;
			else if (c == 'J')
				j = v;
			else
			{
				*(n ? &y : &x) = b->incremental ? (n ? b->y : b->x) + v : v;
				moves = 1;
			}
			break;
		case 'D':
			n = integer(&p, end);
			if (n >= 10)
				b->tool = n;
			else
				op = n;
			break;
		case 'M':
			n = integer(&p, end);
			if (n == 0 || n == 2 || n == 30)
				b->over = 1;
			break;
		default:
			break;
		}
	}
	if (!op && !moves)
		return;
	if (op)
		b->op = op;
	if (b->op == 1)
	{
		if (b->region && b->npt == b->region_from)
			point(b, b->x, b->y);
		if (b->mode == 1)
			draw_to(b, x, y);
		else
			draw_arc(b, x, y, i, j);
	}
	else if (b->region)
		end_contour(b);
	else if (b->op == 3)
		flash(b, x, y);
	b->x = x;
	b->y = y;
}

static void define_aperture(Board *b, const char *p, const char *end)
{
	const int number = integer(&p, end);
	const char *name = p;
	double v[256];
	Aperture *a;
	size_t length, i;
	int n = 0;
	while (p < end && *p != ',')
		p++;
	length = (size_t)(p - name);
	while (p < end && n < 256)
	{
		p++;
		while (p < end && *p == ' ')
			p++;
		v[n++] = decimal(&p, end);
		while (p < end && *p != 'X' && *p != 'x' && *p != ',')
			p++;
	}
	a = new_aperture(b, number);
	if (!a)
		return;
	if (length == 1 && strchr("CROP", *name))
	{
		standard_aperture(b, a, *name, v, n);
		return;
	}
	for (i = b->nmacro; i--;)
		if (b->macro[i].name_n == length && !memcmp(b->macro[i].name, name, length))
		{
			run_macro(b, a, &b->macro[i], v, n);
			return;
		}
	finish_aperture(b, a);
}

/* What is between two %: p is after the first, and the one after is returned. */
static const char *extended(Board *b, const char *p, const char *end)
{
	const char *stop = memchr(p, '%', (size_t)(end - p)), *star;
	const char *after = stop ? stop + 1 : end;
	if (!stop)
		stop = end;
	while (p < stop && (unsigned char)*p <= ' ')
		p++;
	if (starts(p, stop, "AM"))
	{
		Macro *m;
		star = memchr(p, '*', (size_t)(stop - p));
		if (!star)
			return after;
		if (!ecad_grow(&b->macro, &b->cmacro, b->nmacro, 1, sizeof(Macro)))
		{
			b->memory = 1;
			return after;
		}
		m = &b->macro[b->nmacro++];
		m->name = (char *)p + 2;
		m->name_n = (size_t)(star - p) - 2;
		m->body = star + 1;
		m->body_n = (size_t)(stop - star) - 1;
		return after;
	}
	/* old files put several commands in there */
	for (; p < stop && !b->memory; p = star + 1)
	{
		const char *q;
		while (p < stop && (unsigned char)*p <= ' ')
			p++;
		star = memchr(p, '*', (size_t)(stop - p));
		if (!star)
			star = stop;
		if (star - p < 2)
			continue;
		q = p + 2;
		if (starts(p, star, "FS"))
		{
			for (; q < star; q++)
				if (*q == 'L' || *q == 'T' || *q == 'D')
					b->trailing = *q == 'T';
				else if (*q == 'A' || *q == 'I')
					b->incremental = *q == 'I';
				else if ((*q == 'X' || *q == 'Y') && star - q > 2 && digit(q[1]) && digit(q[2]))
				{
					b->digits[*q == 'Y'][0] = q[1] - '0';
					b->digits[*q == 'Y'][1] = q[2] - '0';
					q += 2;
				}
		}
		else if (starts(p, star, "MOMM"))
			b->unit = 1;
		else if (starts(p, star, "MOIN"))
			b->unit = INCH;
		else if (starts(p, star, "ADD"))
			define_aperture(b, p + 3, star);
		else if (starts(p, star, "IPNEG"))
			b->negative = 1;
		else if (starts(p, star, "LP"))
			b->dark = q == star || *q != 'C';
		else if (starts(p, star, "LM"))
		{
			b->mirror_x = q < star && *q == 'X';
			b->mirror_y = q < star && star[-1] == 'Y';
		}
		else if (starts(p, star, "LR"))
			b->turn = decimal(&q, star);
		else if (starts(p, star, "LS"))
		{
			const double v = decimal(&q, star);
			b->scale = v > 0 && v < 1e6 ? v : 1;
		}
		else if (starts(p, star, "SR"))
		{
			end_repeat(b);
			for (; q < star;)
			{
				const char c = *q++;
				if (c == 'X' || c == 'Y')
				{
					const int n = integer(&q, star);
					*(c == 'X' ? &b->nx : &b->ny) = n > 0 ? n : 1;
				}
				else if (c == 'I')
					b->dx = decimal(&q, star) * b->unit;
				else if (c == 'J')
					b->dy = decimal(&q, star) * b->unit;
			}
		}
		else if (starts(p, star, "ABD") && b->nopen < 8)
		{
			q++;
			b->open[b->nopen].outer = b->list;
			b->open[b->nopen++].number = integer(&q, star);
			memset(&b->list, 0, sizeof(b->list));
		}
		else if (starts(p, star, "AB") && q == star && b->nopen)
		{
			Aperture *a;
			if (!ecad_grow(&b->block, &b->cblock, b->nblock, 1, sizeof(List)))
			{
				b->memory = 1;
				return after;
			}
			b->block[b->nblock++] = b->list;
			b->list = b->open[--b->nopen].outer;
			a = new_aperture(b, b->open[b->nopen].number);
			if (!a)
				return after;
			finish_aperture(b, a);
			a->block = (int)b->nblock;
		}
		else
			function(b, p, star);
	}
	return after;
}

int ecad_draw_gerber(const unsigned char *data, size_t size, const char *ext, EcadPicture *pic)
{
	Board b;
	int err;
	board_init(&b, data, size);
	b.ext = ext;
	while (b.p < b.end && !b.memory && !b.over)
	{
		const char *star;
		if ((unsigned char)*b.p <= ' ' || *b.p == '*')
		{
			b.p++;
			continue;
		}
		if (*b.p == '%')
		{
			b.p = extended(&b, b.p + 1, b.end);
			continue;
		}
		star = memchr(b.p, '*', (size_t)(b.end - b.p));
		if (!star)
			star = b.end;
		word(&b, b.p, star);
		b.p = star;
	}
	if (b.region)
		end_contour(&b);
	while (b.nopen)
	{
		/* a block left open: what is in it is not seen */
		free(b.list.o);
		b.list = b.open[--b.nopen].outer;
	}
	end_repeat(&b);
	err = b.memory ? ECAD_ERR_MEMORY : board_draw(&b, pic);
	board_free(&b);
	return err;
}

/* ---- Excellon ---- */

int ecad_draw_drill(const unsigned char *data, size_t size, EcadPicture *pic)
{
	Board b;
	size_t at, pattern = 0, pattern_n = 0;
	int err, header = 0, down = 0, lowers = 0, slot = 0, whole = 2, part = 4, given = 0;
	double lx = 0, ly = 0, sx = 0, sy = 0;
	board_init(&b, data, size);
	b.role = 6;
	b.quadrants = 1;
	b.trailing = 0;
	/* some never say when the tool goes down: it does after each G00 */
	for (at = 0; at + 3 <= size && !lowers; at++)
		lowers = data[at] == 'M' && data[at + 1] == '1' && data[at + 2] == '5';
	b.mode = 0;                      /* 0 while drilling, 1 to 3 while milling */
	/* the unit may come after the tools it is for */
	for (at = 0; at + 6 <= size; at++)
		if ((!at || data[at - 1] == '\n' || data[at - 1] == '\r') && (!memcmp(data + at, "METRIC", 6) || !memcmp(data + at, "M71", 3)))
		{
			b.unit = 1;
			whole = part = 3;
			break;
		}
		else if ((!at || data[at - 1] == '\n' || data[at - 1] == '\r') && (!memcmp(data + at, "INCH", 4) || !memcmp(data + at, "M72", 3)))
			break;
	while (b.p < b.end && !b.memory && !b.over)
	{
		const char *p = b.p, *end;
		double x = b.x, y = b.y, i = 0, j = 0, radius = 0;
		int moves = 0, n, times = 0, travels = 0, copies = 0;
		for (end = p; end < b.end && *end != '\n' && *end != '\r'; end++)
			;
		b.p = end < b.end ? end + 1 : end;
		while (p < end && *p == ' ')
			p++;
		if (p == end)
			continue;
		if (*p == ';')
		{
			const char *q = p;
			/* ;FILE_FORMAT=2:4, as Altium writes */
			for (; end - q > 14; q++)
				if (starts(q, end, "FILE_FORMAT=") && digit(q[12]) && digit(q[14]))
				{
					whole = q[12] - '0';
					part = q[14] - '0';
					given = 1;
				}
			continue;
		}
		if (*p == '%')
		{
			header = 0;
			continue;
		}
		if (starts(p, end, "M48"))
		{
			header = 1;
			continue;
		}
		if (starts(p, end, "METRIC") || starts(p, end, "INCH") || starts(p, end, "M71") || starts(p, end, "M72"))
		{
			const int metric = starts(p, end, "METRIC") || starts(p, end, "M71");
			b.unit = metric ? 1 : INCH;
			if (!given)
			{
				whole = metric ? 3 : 2;
				part = metric ? 3 : 4;
			}
			for (; p < end; p++)
				if (starts(p, end, ",LZ"))
					b.trailing = 1;      /* the zeros that are kept are the first ones */
				else if (starts(p, end, ",TZ"))
					b.trailing = 0;
				else if (starts(p, end, ",0"))
				{
					int k[2] = {0, 0}, after = 0;
					for (p++; p < end && (*p == '0' || *p == '.'); p++)
						if (*p == '.')
							after = 1;
						else
							k[after]++;
					whole = k[0];
					part = k[1];
					given = 1;
					p--;
				}
			continue;
		}
		if (*p == 'T' && end - p > 1 && digit(p[1]))
		{
			double size_of = -1;
			p++;
			n = integer(&p, end);
			for (; p < end; p++)
				if (*p == 'C')
				{
					const char *q = ++p;
					while (q < end && digit(*q))
						q++;
					/* 0.8, or 800 as the coordinates are */
					size_of = (q < end && *q == '.' ? decimal(&p, end) : coordinate(&p, end, whole, part, b.trailing)) * b.unit;
					p--;
				}
			if (size_of >= 0 || !aperture(&b, n))
			{
				Aperture *a = n || size_of > 0 ? new_aperture(&b, n) : NULL;
				if (a)
				{
					double v = (size_of > 0 ? size_of : .8) / b.unit;
					standard_aperture(&b, a, 'C', &v, 1);
				}
			}
			b.tool = n;
			continue;
		}
		/* some leave the header without a word */
		if (*p == 'X' || *p == 'Y' || *p == 'G')
			header = 0;
		if (header)
			continue;
		slot = 0;
		while (p < end && !b.memory)
		{
			const char c = *p++;
			switch (c)
			{
			case 'G':
				n = integer(&p, end);
				if (n == 0)
				{
					b.mode = 1;
					down = 0;
					travels = 1;
				}
				else if (n <= 3)
					b.mode = n;
				else if (n == 5 || n == 81)
				{
					b.mode = 0;
					down = 0;
				}
				else if (n == 85)
				{
					/* a slot, from the place before to the one after */
					slot = 1;
					lx = x;
					ly = y;
				}
				else if (n == 90 || n == 91)
					b.incremental = n == 91;
				else if (n == 92 || n == 93)
					p = end;             /* where the zero is */
				break;
			case 'M':
				n = integer(&p, end);
				if (n == 15)
					down = 1;
				else if (n == 16 || n == 17)
					down = 0;
				else if (n == 30 || n == 0)
					b.over = 1;
				else if (n == 47)
					p = end;
				else if (n == 25)
				{
					pattern = b.list.n;
					pattern_n = 0;
					sx = sy = 0;
				}
				else if (n == 1)
					pattern_n = b.list.n - pattern;
				else if (n == 2)
					copies = 1;
				break;
			case 'R':
				times = integer(&p, end);
				break;
			case 'X':
			case 'Y':
			{
				const double v = coordinate(&p, end, whole, part, b.trailing) * b.unit;
				*(c == 'X' ? &x : &y) = b.incremental || times ? (c == 'X' ? b.x : b.y) + v : v;
				moves = 1;
				break;
			}
			case 'A':
				radius = coordinate(&p, end, whole, part, b.trailing) * b.unit;
				break;
			case 'I':
				i = coordinate(&p, end, whole, part, b.trailing) * b.unit;
				break;
			case 'J':
				j = coordinate(&p, end, whole, part, b.trailing) * b.unit;
				break;
			default:
				break;
			}
		}
		if (!moves)
			continue;
		if (copies)
		{
			/* the holes since M25 once more, further on */
			size_t k;
			sx += b.incremental ? x - b.x : x;
			sy += b.incremental ? y - b.y : y;
			for (k = 0; k < pattern_n; k++)
			{
				Object *o = new_object(&b, &b.list);
				if (!o)
					break;
				*o = b.list.o[pattern + k];
				o->x += sx;
				o->x1 += sx;
				o->y += sy;
				o->y1 += sy;
			}
			continue;
		}
		if (slot)
		{
			b.x = lx;
			b.y = ly;
			draw_to(&b, x, y);
		}
		else if (times)
		{
			const double dx = x - b.x, dy = y - b.y;
			for (n = 0; n < times && n < 100000; n++)
			{
				b.x += dx;
				b.y += dy;
				flash(&b, b.x, b.y);
			}
			x = b.x;
			y = b.y;
		}
		else if (!b.mode)
			flash(&b, x, y);
		else if (travels)
			down = !lowers;
		else if (down && b.mode == 1)
			draw_to(&b, x, y);
		else if (down)
		{
			if (radius > 0)
			{
				/* the centre is on the side that the turn gives */
				const double dx = x - b.x, dy = y - b.y, d = sqrt(dx * dx + dy * dy), t = radius * radius - d * d / 4;
				const double up = d > 0 ? (t > 0 ? sqrt(t) : 0) / d * (b.mode == 2 ? -1 : 1) : 0;
				i = dx / 2 - dy * up;
				j = dy / 2 + dx * up;
			}
			draw_arc(&b, x, y, i, j);
		}
		b.x = x;
		b.y = y;
	}
	err = b.memory ? ECAD_ERR_MEMORY : board_draw(&b, pic);
	board_free(&b);
	return err;
}
