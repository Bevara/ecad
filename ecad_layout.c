/*
 *  The masks of a chip: cells made of polygons and of other cells, as GDSII and
 *  OASIS keep them, and their drawing - see ecad.h.
 *
 *  A chip has far more shapes than the picture has pixels. What is smaller than
 *  a pixel is not gone through: the area that each cell covers on each layer is
 *  known, and it is spread where the cell lies, which is also what drawing all of
 *  its shapes would give.
 */

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "ecad.h"

#define PI 3.14159265358979323846
#define DEPTH 200
#define STEPS 600000000.0            /* shapes or copies gone through, at most */

int ecad_layout_init(EcadLayout *l)
{
	memset(l, 0, sizeof(*l));
	if (!ecad_grow(&l->reps, &l->creps, 0, 1, sizeof(EcadRep)))
		return 0;
	memset(l->reps, 0, sizeof(EcadRep));
	l->reps[0].n = l->reps[0].m = 1;
	l->nreps = 1;
	return 1;
}

void ecad_layout_free(EcadLayout *l)
{
	size_t i;
	for (i = 0; i < l->ncell; i++)
		free(l->cell[i].stat);
	free(l->xy);
	free(l->poly);
	free(l->ref);
	free(l->reps);
	free(l->places);
	free(l->cell);
	free(l->layers);
	free(l->name);
	free(l->text);
	free(l->hash);
	free(l->number);
	memset(l, 0, sizeof(*l));
}

static uint32_t hash_of(const char *s, size_t n)
{
	uint32_t h = 2166136261u;
	while (n--)
		h = (h ^ (unsigned char)*s++) * 16777619u;
	return h;
}

int64_t ecad_name(EcadLayout *l, const char *s, size_t n)
{
	size_t at, i;
	if (l->nname * 2 >= l->nhash)
	{
		const size_t to = l->nhash ? l->nhash * 2 : 256;
		uint32_t *h = calloc(to, sizeof(uint32_t));
		if (!h)
			return -1;
		for (i = 0; i < l->nname; i++)
		{
			at = hash_of(l->text + l->name[i].text, l->name[i].length) & (to - 1);
			while (h[at])
				at = (at + 1) & (to - 1);
			h[at] = (uint32_t)i + 1;
		}
		free(l->hash);
		l->hash = h;
		l->nhash = to;
	}
	for (at = hash_of(s, n) & (l->nhash - 1); l->hash[at]; at = (at + 1) & (l->nhash - 1))
	{
		const EcadName *k = &l->name[l->hash[at] - 1];
		if (k->length == n && !memcmp(l->text + k->text, s, n))
			return l->hash[at] - 1;
	}
	if (l->nname >= ECAD_BY_NUMBER - 1 || !ecad_grow(&l->name, &l->cname, l->nname, 1, sizeof(EcadName)) || !ecad_grow(&l->text, &l->ctext, l->ntext, n + 1, 1))
		return -1;
	memcpy(l->text + l->ntext, s, n);
	l->name[l->nname].text = l->ntext;
	l->name[l->nname].length = n;
	l->name[l->nname].cell = 0;
	l->ntext += n;
	l->hash[at] = (uint32_t)++l->nname;
	return (int64_t)l->nname - 1;
}

int64_t ecad_layer(EcadLayout *l, uint32_t layer, uint32_t datatype)
{
	const uint64_t key = (uint64_t)layer << 32 | datatype;
	size_t i;
	if (l->last_layer < l->nlayers && l->layers[l->last_layer] == key)
		return (int64_t)l->last_layer;
	for (i = 0; i < l->nlayers; i++)
		if (l->layers[i] == key)
			return (int64_t)(l->last_layer = i);
	/* a file has some tens of them; a damaged one could make up any number */
	if (i == 4096)
		return 0;
	if (!ecad_grow(&l->layers, &l->clayers, i, 1, sizeof(uint64_t)))
		return -1;
	l->layers[i] = key;
	l->nlayers++;
	return (int64_t)(l->last_layer = i);
}

int ecad_cell_begin(EcadLayout *l, uint32_t name)
{
	EcadCell *c;
	if (!ecad_grow(&l->cell, &l->ccell, l->ncell, 1, sizeof(EcadCell)))
		return 0;
	c = &l->cell[l->ncell++];
	memset(c, 0, sizeof(*c));
	c->name = name;
	c->poly = l->npoly;
	c->ref = l->nref;
	return 1;
}

static int32_t fit(int64_t v)
{
	return v > INT32_MAX ? INT32_MAX : v < -INT32_MAX ? -INT32_MAX : (int32_t)v;
}

int ecad_add_polygon(EcadLayout *l, uint32_t layer, const int64_t *xy, size_t n, uint32_t rep, int hair)
{
	EcadPoly *p;
	size_t i;
	if (!l->ncell || !n)
		return 1;
	if (n > 1 && xy[0] == xy[2 * n - 2] && xy[1] == xy[2 * n - 1])
		n--;                         /* closed */
	if (!hair && n < 3)
		return 1;
	if (l->nxy > UINT32_MAX - 2 * n || !ecad_grow(&l->xy, &l->cxy, l->nxy, 2 * n, sizeof(int32_t)) || !ecad_grow(&l->poly, &l->cpoly, l->npoly, 1, sizeof(EcadPoly)))
		return 0;
	p = &l->poly[l->npoly++];
	p->first = (uint32_t)(l->nxy / 2);
	p->layer = layer;
	p->rep = rep;
	p->hair = hair;
	if (!hair && n == 4 && ((xy[0] == xy[2] && xy[3] == xy[5] && xy[4] == xy[6] && xy[7] == xy[1]) || (xy[1] == xy[3] && xy[2] == xy[4] && xy[5] == xy[7] && xy[6] == xy[0])))
	{
		p->n = 2;
		l->xy[l->nxy++] = fit(xy[0] < xy[4] ? xy[0] : xy[4]);
		l->xy[l->nxy++] = fit(xy[1] < xy[5] ? xy[1] : xy[5]);
		l->xy[l->nxy++] = fit(xy[0] < xy[4] ? xy[4] : xy[0]);
		l->xy[l->nxy++] = fit(xy[1] < xy[5] ? xy[5] : xy[1]);
	}
	else
	{
		p->n = (uint32_t)n;
		for (i = 0; i < 2 * n; i++)
			l->xy[l->nxy++] = fit(xy[i]);
	}
	l->cell[l->ncell - 1].npoly++;
	return 1;
}

int ecad_add_path(EcadLayout *l, uint32_t layer, const int64_t *xy, size_t n, double half, double begin, double end, int round, uint32_t rep)
{
	int64_t *out;
	double *p, a, x, y;
	size_t i, k, total = 0;
	int ok, side, j;
	if (!n)
		return 1;
	if (!(half > 0) && !(half < 0))
	{
		/* without a width: only seen as a thin line */
		return n < 2 ? 1 : ecad_add_polygon(l, layer, xy, n, rep, 1);
	}
	half = fabs(half);
	p = malloc((n + 1) * 2 * sizeof(double));
	out = malloc((4 * n + 48) * 2 * sizeof(int64_t));
	if (!p || !out)
	{
		free(p);
		free(out);
		return 0;
	}
	for (i = k = 0; i < n; i++)
		if (!k || xy[2 * i] != p[2 * k - 2] || xy[2 * i + 1] != p[2 * k - 1])
		{
			p[2 * k] = (double)xy[2 * i];
			p[2 * k + 1] = (double)xy[2 * i + 1];
			k++;
		}
	n = k;
	if (n == 1)
	{
		/* one place: what the ends add around it */
		if (!round && begin + end <= 0)
		{
			free(p);
			free(out);
			return 1;
		}
		p[2] = p[0];
		p[3] = p[1];
		n = 2;
	}
	/* the left side from the first to the last, then the other way round */
	for (side = 0; side < 2; side++)
	{
		for (i = 0; i < n; i++)
		{
			const double *at = p + 2 * (side ? n - 1 - i : i), *before = side ? at + 2 : at - 2, *after = side ? at - 2 : at + 2;
			double u0 = 0, v0 = 0, u1 = 0, v1 = 0, q;
			if (i)
			{
				u0 = at[0] - before[0];
				v0 = at[1] - before[1];
				q = sqrt(u0 * u0 + v0 * v0);
				u0 = q > 0 ? u0 / q : side ? -1 : 1;
				v0 = q > 0 ? v0 / q : 0;
			}
			if (i + 1 < n)
			{
				u1 = after[0] - at[0];
				v1 = after[1] - at[1];
				q = sqrt(u1 * u1 + v1 * v1);
				u1 = q > 0 ? u1 / q : side ? -1 : 1;
				v1 = q > 0 ? v1 / q : 0;
			}
			if (!i)
			{
				const double back = side ? end : begin;
				out[total++] = ecad_round(at[0] - back * u1 - half * v1);
				out[total++] = ecad_round(at[1] - back * v1 + half * u1);
			}
			else if (i + 1 == n)
			{
				const double more = side ? begin : end;
				out[total++] = ecad_round(at[0] + more * u0 - half * v0);
				out[total++] = ecad_round(at[1] + more * v0 + half * u0);
				if (round)
				{
					a = atan2(u0, -v0);      /* where the left side is */
					for (j = 1; j < 16; j++)
					{
						x = at[0] + half * cos(a - PI * j / 16);
						y = at[1] + half * sin(a - PI * j / 16);
						out[total++] = ecad_round(x);
						out[total++] = ecad_round(y);
					}
				}
			}
			else
			{
				const double c = 1 + u0 * u1 + v0 * v1;
				if (c > .3)
				{
					out[total++] = ecad_round(at[0] - half * (v0 + v1) / c);
					out[total++] = ecad_round(at[1] + half * (u0 + u1) / c);
				}
				else
				{
					/* a sharp turn: the corner is cut half a width further */
					out[total++] = ecad_round(at[0] - half * v0 + half * u0);
					out[total++] = ecad_round(at[1] + half * u0 + half * v0);
					out[total++] = ecad_round(at[0] - half * v1 - half * u1);
					out[total++] = ecad_round(at[1] + half * u1 - half * v1);
				}
			}
		}
	}
	ok = ecad_add_polygon(l, layer, out, total / 2, rep, 0);
	free(p);
	free(out);
	return ok;
}

int ecad_add_ref(EcadLayout *l, const EcadRef *r)
{
	if (!l->ncell)
		return 1;
	if (!ecad_grow(&l->ref, &l->cref, l->nref, 1, sizeof(EcadRef)))
		return 0;
	l->ref[l->nref++] = *r;
	l->cell[l->ncell - 1].nref++;
	return 1;
}

/* ---- the measure of the cells ---- */

typedef struct
{
	double m[6];                     /* x' = m0 x + m1 y + m2, y' = m3 x + m4 y + m5 */
} Place;

static void place_of(const EcadRef *r, Place *p)
{
	const int quarter = r->angle == 90 * floor(r->angle / 90);
	const double a = r->angle * PI / 180, f = r->flip ? -1 : 1;
	double c = cos(a) * r->mag, s = sin(a) * r->mag;
	if (quarter)
	{
		static const int cosine[4] = {1, 0, -1, 0};
		const int q = (int)(r->angle / 90 - 4 * floor(r->angle / 360)) & 3;
		c = cosine[q] * r->mag;
		s = cosine[(q + 3) & 3] * r->mag;
	}
	p->m[0] = c;
	p->m[1] = -s * f;
	p->m[2] = r->x;
	p->m[3] = s;
	p->m[4] = c * f;
	p->m[5] = r->y;
}

static void place_in(const Place *out, const Place *in, Place *p)
{
	const double *a = out->m, *b = in->m;
	p->m[0] = a[0] * b[0] + a[1] * b[3];
	p->m[1] = a[0] * b[1] + a[1] * b[4];
	p->m[2] = a[0] * b[2] + a[1] * b[5] + a[2];
	p->m[3] = a[3] * b[0] + a[4] * b[3];
	p->m[4] = a[3] * b[1] + a[4] * b[4];
	p->m[5] = a[3] * b[2] + a[4] * b[5] + a[5];
}

static void box_empty(double *b)
{
	b[0] = b[1] = HUGE_VAL;
	b[2] = b[3] = -HUGE_VAL;
}

static void box_add(double *b, double x, double y)
{
	b[0] = x < b[0] ? x : b[0];
	b[1] = y < b[1] ? y : b[1];
	b[2] = x > b[2] ? x : b[2];
	b[3] = y > b[3] ? y : b[3];
}

/* The box of a box once it is placed. */
static void box_place(const double *b, const Place *p, double *out)
{
	int i;
	box_empty(out);
	for (i = 0; i < 4; i++)
	{
		const double x = b[i & 1 ? 2 : 0], y = b[i & 2 ? 3 : 1];
		box_add(out, p->m[0] * x + p->m[1] * y + p->m[2], p->m[3] * x + p->m[4] * y + p->m[5]);
	}
}

static double rep_count(const EcadRep *r)
{
	return r->m ? (double)r->n * r->m : r->n;
}

static double poly_measure(const EcadLayout *l, const EcadPoly *p, double *box)
{
	const int32_t *xy = l->xy + 2 * (size_t)p->first;
	double area = 0;
	size_t i, k;
	box_empty(box);
	for (i = 0; i < p->n; i++)
		box_add(box, xy[2 * i], xy[2 * i + 1]);
	if (p->hair)
		return 0;
	if (p->n == 2)
		return (box[2] - box[0]) * (box[3] - box[1]);
	for (i = 0, k = p->n - 1; i < p->n; k = i++)
		area += ((double)xy[2 * k] - xy[0]) * ((double)xy[2 * i + 1] - xy[1]) - ((double)xy[2 * i] - xy[0]) * ((double)xy[2 * k + 1] - xy[1]);
	return fabs(area) / 2;
}

typedef struct
{
	EcadLayout *l;
	int32_t *slot;                   /* of each layer in found, or -1 */
	EcadStat *found;
	uint32_t n;
	EcadPoly *sorted;
	size_t csorted;
} Measure;

static void found_add(Measure *m, uint32_t layer, double area, const double *box, const EcadRep *r)
{
	EcadStat *s;
	if (!(box[2] >= box[0]))
		return;
	if (m->slot[layer] < 0)
	{
		m->slot[layer] = (int32_t)m->n;
		s = &m->found[m->n++];
		s->layer = layer;
		s->area = 0;
		box_empty(s->box);
	}
	s = &m->found[m->slot[layer]];
	s->area += area * rep_count(r);
	box_add(s->box, box[0] + r->box[0], box[1] + r->box[1]);
	box_add(s->box, box[2] + r->box[2], box[3] + r->box[3]);
}

static int by_layer(const void *a, const void *b)
{
	const uint32_t p = ((const EcadStat *)a)->layer, q = ((const EcadStat *)b)->layer;
	return p < q ? -1 : p > q;
}

static int measure(Measure *m, uint32_t at, int depth)
{
	EcadLayout *l = m->l;
	EcadCell *c = &l->cell[at];
	double box[4], shapes = 0;
	size_t i, k;
	uint32_t j;
	c->state = 1;
	for (i = 0; i < c->nref; i++)
	{
		EcadRef *r = &l->ref[c->ref + i];
		if (r->cell == UINT32_MAX)
			continue;
		if (l->cell[r->cell].state == 1 || depth == DEPTH)
			r->cell = UINT32_MAX;    /* a cell inside of itself */
		else if (!l->cell[r->cell].state && !measure(m, r->cell, depth + 1))
			return 0;
	}
	m->n = 0;
	for (i = 0; i < c->npoly; i++)
	{
		const EcadPoly *p = &l->poly[c->poly + i];
		const double area = poly_measure(l, p, box);
		found_add(m, p->layer, area, box, &l->reps[p->rep]);
		shapes += rep_count(&l->reps[p->rep]);
	}
	for (i = 0; i < c->nref; i++)
	{
		const EcadRef *r = &l->ref[c->ref + i];
		const EcadCell *in;
		Place p;
		if (r->cell == UINT32_MAX)
			continue;
		in = &l->cell[r->cell];
		place_of(r, &p);
		for (j = 0; j < in->nstat; j++)
		{
			box_place(in->stat[j].box, &p, box);
			found_add(m, in->stat[j].layer, in->stat[j].area * r->mag * r->mag, box, &l->reps[r->rep]);
		}
		shapes += in->shapes * rep_count(&l->reps[r->rep]);
	}
	for (j = 0; j < m->n; j++)
		m->slot[m->found[j].layer] = -1;
	if (m->n)
	{
		qsort(m->found, m->n, sizeof(EcadStat), by_layer);
		c->stat = malloc(m->n * sizeof(EcadStat));
		if (!c->stat)
			return 0;
		memcpy(c->stat, m->found, m->n * sizeof(EcadStat));
	}
	c->nstat = m->n;
	c->shapes = shapes;
	/* the polygons, layer by layer */
	for (i = 1; i < c->npoly && l->poly[c->poly + i - 1].layer <= l->poly[c->poly + i].layer; i++)
		;
	if (i < c->npoly)
	{
		size_t sum = 0;
		if (!ecad_grow(&m->sorted, &m->csorted, 0, c->npoly, sizeof(EcadPoly)))
			return 0;
		for (j = 0; j < c->nstat; j++)
			m->slot[c->stat[j].layer] = 0;
		for (i = 0; i < c->npoly; i++)
			m->slot[l->poly[c->poly + i].layer]++;
		for (j = 0; j < c->nstat; j++)
		{
			k = (size_t)m->slot[c->stat[j].layer];
			m->slot[c->stat[j].layer] = (int32_t)sum;
			sum += k;
		}
		for (i = 0; i < c->npoly; i++)
			m->sorted[m->slot[l->poly[c->poly + i].layer]++] = l->poly[c->poly + i];
		memcpy(l->poly + c->poly, m->sorted, c->npoly * sizeof(EcadPoly));
		for (j = 0; j < c->nstat; j++)
			m->slot[c->stat[j].layer] = -1;
	}
	c->state = 2;
	return 1;
}

static int by_number(const void *a, const void *b)
{
	const uint32_t p = *(const uint32_t *)a, q = *(const uint32_t *)b;
	return p < q ? -1 : p > q;
}

/* Among the first count numbers, which are in order; count if it is not there. */
static size_t find_number(const EcadLayout *l, size_t count, uint32_t n)
{
	size_t lo = 0, hi = count;
	while (lo < hi)
	{
		const size_t mid = (lo + hi) / 2;
		if (l->number[mid].number < n)
			lo = mid + 1;
		else
			hi = mid;
	}
	return lo < count && l->number[lo].number == n ? lo : count;
}

/* The cell that a reference names, or UINT32_MAX. */
static uint32_t resolve(const EcadLayout *l, uint32_t key)
{
	if (key & ECAD_BY_NUMBER)
	{
		const size_t at = find_number(l, l->nnumber, key & ~ECAD_BY_NUMBER);
		if (at == l->nnumber)
			return UINT32_MAX;
		key = l->number[at].name;
	}
	return key < l->nname && l->name[key].cell ? l->name[key].cell - 1 : UINT32_MAX;
}

int ecad_layout_finish(EcadLayout *l)
{
	Measure m;
	size_t i, k, named;
	int ok = 1;
	if (!l->ncell)
		return ECAD_ERR_EMPTY;
	memset(&m, 0, sizeof(m));
	m.l = l;
	if (l->nnumber)
		qsort(l->number, l->nnumber, sizeof(*l->number), by_number);
	named = l->nnumber;
	for (i = 0; i < l->ncell; i++)
	{
		uint32_t *name = &l->cell[i].name;
		if (*name & ECAD_BY_NUMBER)
		{
			const uint32_t n = *name & ~ECAD_BY_NUMBER;
			k = find_number(l, named, n);
			*name = k < named ? l->number[k].name : UINT32_MAX;
			if (*name == UINT32_MAX)
			{
				/* numbered but never named: the number stands for it */
				if (!ecad_grow(&l->number, &l->cnumber, l->nnumber, 1, sizeof(*l->number)) || !ecad_grow(&l->name, &l->cname, l->nname, 1, sizeof(EcadName)))
					return ECAD_ERR_MEMORY;
				memset(&l->name[l->nname], 0, sizeof(EcadName));
				l->number[l->nnumber].number = n;
				l->number[l->nnumber++].name = *name = (uint32_t)l->nname++;
			}
		}
		if (*name < l->nname && !l->name[*name].cell)
			l->name[*name].cell = (uint32_t)i + 1;
	}
	if (l->nnumber)
		qsort(l->number, l->nnumber, sizeof(*l->number), by_number);
	for (i = 0; i < l->nref; i++)
	{
		EcadRef *r = &l->ref[i];
		r->cell = resolve(l, r->cell);
		if (r->cell != UINT32_MAX)
			l->cell[r->cell].used = 1;
		if (!(fabs(r->mag) > 1e-9 && fabs(r->mag) < 1e9) || !(fabs(r->angle) < 1e9))
			r->cell = UINT32_MAX;
	}
	for (i = 0; i < l->nreps; i++)
	{
		EcadRep *r = &l->reps[i];
		box_empty(r->box);
		if (r->m)
			for (k = 0; k < 4; k++)
			{
				const double u = k & 1 ? r->n - 1.0 : 0, v = k & 2 ? r->m - 1.0 : 0;
				box_add(r->box, u * r->ax + v * r->bx, u * r->ay + v * r->by);
			}
		else
			for (k = 0; k < r->n; k++)
				box_add(r->box, l->places[2 * ((size_t)r->first + k)], l->places[2 * ((size_t)r->first + k) + 1]);
	}
	m.slot = malloc((l->nlayers + 1) * sizeof(int32_t));
	m.found = malloc((l->nlayers + 1) * sizeof(EcadStat));
	if (!m.slot || !m.found)
		ok = 0;
	for (i = 0; ok && i < l->nlayers; i++)
		m.slot[i] = -1;
	for (i = 0; ok && i < l->ncell; i++)
		if (!l->cell[i].state)
			ok = measure(&m, (uint32_t)i, 0);
	free(m.slot);
	free(m.found);
	free(m.sorted);
	return ok ? ECAD_OK : ECAD_ERR_MEMORY;
}

static double cell_extent(const EcadCell *c, double *box)
{
	uint32_t j;
	box_empty(box);
	for (j = 0; j < c->nstat; j++)
	{
		box_add(box, c->stat[j].box[0], c->stat[j].box[1]);
		box_add(box, c->stat[j].box[2], c->stat[j].box[3]);
	}
	return c->nstat ? (box[2] - box[0] + 1) * (box[3] - box[1] + 1) : 0;
}

/* The cell that no other one uses; the widest when there are several. */
int64_t ecad_layout_top(const EcadLayout *l)
{
	int64_t top = -1;
	double most = 0, box[4];
	size_t i;
	int pass;
	for (pass = 0; pass < 2 && top < 0; pass++)
		for (i = 0; i < l->ncell; i++)
		{
			const EcadCell *c = &l->cell[i];
			const EcadName *n = c->name < l->nname ? &l->name[c->name] : NULL;
			const double s = cell_extent(c, box);
			if (c->used && !pass)
				continue;
			if (n && n->length > 3 && !memcmp(l->text + n->text, "$$$", 3))
				continue;            /* notes that KLayout leaves for itself */
			if (s > most)
			{
				most = s;
				top = (int64_t)i;
			}
		}
	return top;
}

/* ---- the drawing ---- */

typedef struct
{
	EcadLayout *l;
	EcadCover *c;
	double steps;
	double *px;
	size_t cpx;
	int memory;
} Draw;

static const EcadStat *stat_of(const EcadCell *c, uint32_t layer)
{
	uint32_t lo = 0, hi = c->nstat;
	while (lo < hi)
	{
		const uint32_t mid = (lo + hi) / 2;
		if (c->stat[mid].layer < layer)
			lo = mid + 1;
		else
			hi = mid;
	}
	return lo < c->nstat && c->stat[lo].layer == layer ? &c->stat[lo] : NULL;
}

/* Copies closer to one another than the pixels: their area is spread over all
 * the place that they take. Returns 0 when this is not the case. box and area are
 * those of one copy, before p. */
static int draw_dense(Draw *d, const EcadRep *r, const Place *p, const double *box, double area)
{
	double ax = r->ax, ay = r->ay, bx = r->bx, by = r->by, cross, xy[8], u, v;
	int i;
	if (!r->m || (double)r->n * r->m < 4)
		return 0;
	u = r->n > 1 ? fabs(p->m[0] * ax + p->m[1] * ay) + fabs(p->m[3] * ax + p->m[4] * ay) : 0;
	v = r->m > 1 ? fabs(p->m[0] * bx + p->m[1] * by) + fabs(p->m[3] * bx + p->m[4] * by) : 0;
	if (u > 1 || v > 1)
		return 0;
	if (r->n == 1 || (!ax && !ay))
	{
		ax = fabs(by) >= fabs(bx) ? box[2] - box[0] : 0;
		ay = ax ? 0 : box[3] - box[1];
	}
	if (r->m == 1 || (!bx && !by))
	{
		by = fabs(ax) >= fabs(ay) ? box[3] - box[1] : 0;
		bx = by ? 0 : box[2] - box[0];
	}
	cross = fabs(ax * by - ay * bx);
	if (!(cross > 0))
		return 0;
	for (i = 0; i < 4; i++)
	{
		const double s = i == 1 || i == 2 ? r->n : 0, t = i > 1 ? r->m : 0;
		/* a step to the left leaves from the right side of the first copy */
		const double x = (ax + bx < 0 ? box[2] : box[0]) + s * ax + t * bx, y = (ay + by < 0 ? box[3] : box[1]) + s * ay + t * by;
		xy[2 * i] = p->m[0] * x + p->m[1] * y + p->m[2];
		xy[2 * i + 1] = p->m[3] * x + p->m[4] * y + p->m[5];
	}
	ecad_cover_polygon(d->c, xy, 4, area < cross ? area / cross : 1);
	return 1;
}

static void draw_poly(Draw *d, const EcadPoly *q, const Place *p)
{
	const int32_t *xy = d->l->xy + 2 * (size_t)q->first;
	const double *m = p->m;
	double low[2], high[2], area = 0;
	size_t i, k;
	if (q->hair)
	{
		for (i = 1; i < q->n; i++)
		{
			const double x0 = m[0] * xy[2 * i - 2] + m[1] * xy[2 * i - 1] + m[2], y0 = m[3] * xy[2 * i - 2] + m[4] * xy[2 * i - 1] + m[5];
			const double x1 = m[0] * xy[2 * i] + m[1] * xy[2 * i + 1] + m[2], y1 = m[3] * xy[2 * i] + m[4] * xy[2 * i + 1] + m[5];
			const double u = x1 - x0, v = y1 - y0, s = sqrt(u * u + v * v), a = s > 0 ? -v / s / 2 : 0, b = s > 0 ? u / s / 2 : .5;
			double t[8];
			t[0] = x0 + a, t[1] = y0 + b, t[2] = x1 + a, t[3] = y1 + b, t[4] = x1 - a, t[5] = y1 - b, t[6] = x0 - a, t[7] = y0 - b;
			ecad_cover_polygon(d->c, t, 4, 1);
		}
		d->steps -= q->n;
		return;
	}
	if (q->n == 2 && ((m[1] == 0 && m[3] == 0) || (m[0] == 0 && m[4] == 0)))
	{
		const double x0 = m[0] * xy[0] + m[1] * xy[1] + m[2], y0 = m[3] * xy[0] + m[4] * xy[1] + m[5];
		const double x1 = m[0] * xy[2] + m[1] * xy[3] + m[2], y1 = m[3] * xy[2] + m[4] * xy[3] + m[5];
		ecad_cover_rect(d->c, x0 < x1 ? x0 : x1, y0 < y1 ? y0 : y1, x0 < x1 ? x1 : x0, y0 < y1 ? y1 : y0, 1);
		return;
	}
	k = q->n == 2 ? 4 : q->n;
	if (!ecad_grow(&d->px, &d->cpx, 0, 2 * k, sizeof(double)))
	{
		d->memory = 1;
		return;
	}
	for (i = 0; i < k; i++)
	{
		const double x = q->n == 2 ? xy[i == 1 || i == 2 ? 2 : 0] : xy[2 * i], y = q->n == 2 ? xy[i > 1 ? 3 : 1] : xy[2 * i + 1];
		double *t = d->px + 2 * i;
		int j;
		t[0] = m[0] * x + m[1] * y + m[2];
		t[1] = m[3] * x + m[4] * y + m[5];
		for (j = 0; j < 2; j++)
		{
			if (!i || t[j] < low[j])
				low[j] = t[j];
			if (!i || t[j] > high[j])
				high[j] = t[j];
		}
		if (i)
			area += (t[-2] - d->px[0]) * (t[1] - d->px[1]) - (t[0] - d->px[0]) * (t[-1] - d->px[1]);
	}
	d->steps -= (double)k / 8;
	if (floor(low[0]) == floor(high[0]) && floor(low[1]) == floor(high[1]))
	{
		/* inside of one pixel */
		const int x = (int)low[0], y = (int)low[1];
		if (low[0] >= 0 && low[1] >= 0 && x < d->c->w && y < d->c->h)
		{
			float *s = &d->c->sum[(size_t)y * d->c->w + x];
			const double t = *s + fabs(area) / 2;
			*s = t > 1 ? 1 : (float)t;
		}
		return;
	}
	ecad_cover_polygon(d->c, d->px, k, 1);
}

static void draw_cell(Draw *d, const EcadCell *c, uint32_t layer, const Place *p)
{
	EcadLayout *l = d->l;
	size_t lo = c->poly, hi = c->poly + c->npoly, i, k;
	double box[4];
	while (lo < hi)
	{
		const size_t mid = (lo + hi) / 2;
		if (l->poly[mid].layer < layer)
			lo = mid + 1;
		else
			hi = mid;
	}
	for (i = lo; i < c->poly + c->npoly && l->poly[i].layer == layer; i++)
	{
		const EcadPoly *q = &l->poly[i];
		const EcadRep *r = &l->reps[q->rep];
		const double n = rep_count(r);
		Place at = *p;
		if (--d->steps < 0 || d->memory)
			return;
		if (n == 1 && r->m)
		{
			draw_poly(d, q, p);
			continue;
		}
		if (r->m && !q->hair)
		{
			const double area = poly_measure(l, q, box);
			if (draw_dense(d, r, p, box, area))
				continue;
		}
		for (k = 0; k < (size_t)n; k++)
		{
			const double x = r->m ? (double)(k % r->n) * r->ax + (double)(k / r->n) * r->bx : l->places[2 * (r->first + k)];
			const double y = r->m ? (double)(k % r->n) * r->ay + (double)(k / r->n) * r->by : l->places[2 * (r->first + k) + 1];
			at.m[2] = p->m[2] + p->m[0] * x + p->m[1] * y;
			at.m[5] = p->m[5] + p->m[3] * x + p->m[4] * y;
			if (--d->steps < 0 || d->memory)
				return;
			draw_poly(d, q, &at);
		}
	}
	for (i = 0; i < c->nref; i++)
	{
		const EcadRef *q = &l->ref[c->ref + i];
		const EcadRep *r = &l->reps[q->rep];
		const EcadCell *in;
		const EcadStat *s;
		Place own, at;
		double n, px[4], w, h;
		if (--d->steps < 0 || d->memory)
			return;
		if (q->cell == UINT32_MAX || !(s = stat_of(&l->cell[q->cell], layer)))
			continue;
		in = &l->cell[q->cell];
		n = rep_count(r);
		place_of(q, &own);
		if (n > 1 && r->m)
		{
			box_place(s->box, &own, box);
			if (draw_dense(d, r, p, box, s->area * q->mag * q->mag))
				continue;
		}
		place_in(p, &own, &at);
		box_place(s->box, &at, px);
		w = px[2] - px[0];
		h = px[3] - px[1];
		for (k = 0; k < (size_t)n; k++)
		{
			const double x = r->m ? (double)(k % r->n) * r->ax + (double)(k / r->n) * r->bx : l->places[2 * (r->first + k)];
			const double y = r->m ? (double)(k % r->n) * r->ay + (double)(k / r->n) * r->by : l->places[2 * (r->first + k) + 1];
			const double dx = p->m[0] * x + p->m[1] * y, dy = p->m[3] * x + p->m[4] * y;
			if (--d->steps < 0 || d->memory)
				return;
			if (w < .7 && h < .7 && w * h > 0 && in->shapes > 2)
			{
				const double a = s->area * fabs(at.m[0] * at.m[4] - at.m[1] * at.m[3]) / (w * h);
				ecad_cover_rect(d->c, px[0] + dx, px[1] + dy, px[2] + dx, px[3] + dy, a < 1 ? a : 1);
			}
			else
			{
				Place one = at;
				one.m[2] += dx;
				one.m[5] += dy;
				draw_cell(d, in, layer, &one);
			}
		}
	}
}

static int by_key(const void *a, const void *b)
{
	const uint64_t p = **(const uint64_t *const *)a, q = **(const uint64_t *const *)b;
	return p < q ? -1 : p > q;
}

int ecad_layout_draw(EcadLayout *l, EcadPicture *pic)
{
	static const unsigned char tint[16][3] = {
		{214, 60, 60}, {52, 108, 214}, {38, 156, 82}, {224, 142, 32}, {146, 74, 196}, {24, 160, 176}, {206, 72, 144}, {132, 142, 36},
		{94, 86, 208}, {196, 98, 58}, {28, 128, 128}, {176, 52, 92}, {88, 148, 40}, {70, 132, 196}, {168, 116, 56}, {112, 112, 124}};
	const int64_t top = ecad_layout_top(l);
	const uint64_t **keys = NULL;
	uint32_t *order = NULL, *rank = NULL, i, j;
	EcadCover cover;
	const EcadCell *c;
	float *rgb = NULL;
	double box[4], bw, bh, k, side, left = STEPS;
	size_t n, pixel;
	Place p;
	Draw d;
	int err = ECAD_ERR_MEMORY, w, h;
	if (top < 0)
		return ECAD_ERR_EMPTY;
	c = &l->cell[top];
	cell_extent(c, box);
	bw = box[2] - box[0];
	bh = box[3] - box[1];
	side = bw > bh ? bw : bh;
	if (!(side > 0))
		return ECAD_ERR_EMPTY;
	k = (ECAD_SIDE - 2 * ECAD_MARGIN) / side;
	w = (int)ceil(bw * k + 2 * ECAD_MARGIN - 1e-6);
	h = (int)ceil(bh * k + 2 * ECAD_MARGIN - 1e-6);
	w = w < ECAD_LEAST_SIDE ? ECAD_LEAST_SIDE : w > ECAD_SIDE ? ECAD_SIDE : w;
	h = h < ECAD_LEAST_SIDE ? ECAD_LEAST_SIDE : h > ECAD_SIDE ? ECAD_SIDE : h;
	n = (size_t)w * h;
	/* y goes up in a chip */
	p.m[0] = k;
	p.m[1] = 0;
	p.m[2] = w / 2.0 - k * (box[0] + box[2]) / 2;
	p.m[3] = 0;
	p.m[4] = -k;
	p.m[5] = h / 2.0 + k * (box[1] + box[3]) / 2;

	memset(&d, 0, sizeof(d));
	if (!ecad_cover_init(&cover, w, h))
		return err;
	keys = malloc((l->nlayers + 1) * sizeof(*keys));
	rank = malloc((l->nlayers + 1) * sizeof(*rank));
	order = malloc((c->nstat + 1) * sizeof(*order));
	rgb = malloc(3 * n * sizeof(float));
	if (!keys || !rank || !order || !rgb)
		goto done;
	/* the colours go by the numbers of the layers, not by their place in the file */
	for (i = 0; i < l->nlayers; i++)
		keys[i] = &l->layers[i];
	qsort(keys, l->nlayers, sizeof(*keys), by_key);
	for (i = 0; i < l->nlayers; i++)
		rank[keys[i] - l->layers] = i;
	/* the layers that cover the most are painted first, under the others */
	for (i = 0; i < c->nstat; i++)
	{
		for (j = i; j && c->stat[order[j - 1]].area < c->stat[i].area; j--)
			order[j] = order[j - 1];
		order[j] = i;
	}
	for (pixel = 0; pixel < 3 * n; pixel++)
		rgb[pixel] = 255;
	d.l = l;
	d.c = &cover;
	for (i = 0; i < c->nstat && !d.memory; i++)
	{
		const uint32_t layer = c->stat[order[i]].layer;
		const unsigned char *t = tint[rank[layer] % 16];
		/* each layer has its share of the time, with what the others left */
		const double share = left / (c->nstat - i);
		d.steps = share;
		if (i)
			memset(cover.sum, 0, n * sizeof(float));
		draw_cell(&d, c, layer, &p);
		if (d.steps < 0)
			pic->partial = 1;
		left -= share - d.steps;
		for (pixel = 0; pixel < n; pixel++)
			if (cover.sum[pixel] > 0)
			{
				const float a = .55f * cover.sum[pixel];
				float *q = rgb + 3 * pixel;
				q[0] += a * (t[0] - q[0]);
				q[1] += a * (t[1] - q[1]);
				q[2] += a * (t[2] - q[2]);
			}
	}
	if (d.memory)
		goto done;
	pic->rgb = malloc(3 * n);
	if (!pic->rgb)
		goto done;
	for (pixel = 0; pixel < 3 * n; pixel++)
		pic->rgb[pixel] = (unsigned char)(rgb[pixel] + .5f);
	pic->w = (unsigned int)w;
	pic->h = (unsigned int)h;
	err = ECAD_OK;
done:
	free(d.px);
	free(keys);
	free(rank);
	free(order);
	free(rgb);
	ecad_cover_free(&cover);
	return err;
}
