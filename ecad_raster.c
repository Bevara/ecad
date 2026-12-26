/*
 *  How much of each pixel a shape covers, exactly - see ecad.h.
 */

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "ecad.h"

int64_t ecad_round(double v)
{
	return (int64_t)(v < 0 ? ceil(v - .5) : floor(v + .5));
}

int ecad_grow(void *array, size_t *cap, size_t count, size_t more, size_t item)
{
	void **a = (void **)array, *p;
	size_t to;
	if (more <= *cap - count)
		return 1;
	if (more > (size_t)-1 / 2 / item - count)
		return 0;
	to = count + more;
	if (to < *cap + *cap / 2)
		to = *cap + *cap / 2;
	if (to < 16)
		to = 16;
	if (to > (size_t)-1 / item)
		return 0;
	p = realloc(*a, to * item);
	if (!p)
		return 0;
	*a = p;
	*cap = to;
	return 1;
}

int ecad_cover_init(EcadCover *c, int w, int h)
{
	int y;
	memset(c, 0, sizeof(*c));
	c->w = w;
	c->h = h;
	c->sum = calloc((size_t)w * h, sizeof(float));
	c->acc = calloc((size_t)(w + 2) * h, sizeof(float));
	c->lo = malloc(h * sizeof(int));
	c->hi = malloc(h * sizeof(int));
	if (!c->sum || !c->acc || !c->lo || !c->hi)
	{
		ecad_cover_free(c);
		return 0;
	}
	for (y = 0; y < h; y++)
	{
		c->lo[y] = w + 2;
		c->hi[y] = -1;
	}
	return 1;
}

void ecad_cover_free(EcadCover *c)
{
	free(c->sum);
	free(c->acc);
	free(c->lo);
	free(c->hi);
	memset(c, 0, sizeof(*c));
}

/* Each edge leaves in the pixels it crosses the change of the covered area; the
 * running sum along a row then gives the area itself. */
static void edge(EcadCover *c, double x0, double y0, double x1, double y1)
{
	double dir = 1, dxdy, x;
	int y, last;
	if (y0 == y1)
		return;
	if (y0 > y1)
	{
		double t = x0;
		x0 = x1;
		x1 = t;
		t = y0;
		y0 = y1;
		y1 = t;
		dir = -1;
	}
	if (y1 <= 0 || y0 >= c->h)
		return;
	dxdy = (x1 - x0) / (y1 - y0);
	x = x0;
	if (y0 < 0)
	{
		x -= y0 * dxdy;
		y0 = 0;
	}
	if (y1 > c->h)
		y1 = c->h;
	last = (int)ceil(y1);
	for (y = (int)y0; y < last; y++)
	{
		float *row = c->acc + (size_t)y * (c->w + 2);
		const double top = y > y0 ? y : y0, bottom = y + 1 < y1 ? y + 1 : y1, dy = bottom - top;
		const double next = x + dxdy * dy, d = dy * dir;
		double a = x < next ? x : next, b = x < next ? next : x;
		int i, j;
		x = next;
		if (dy <= 0)
			continue;
		a = a < 0 ? 0 : a > c->w ? c->w : a;
		b = b < 0 ? 0 : b > c->w ? c->w : b;
		i = (int)a;
		j = (int)ceil(b);
		if (j <= i + 1)
		{
			const double mid = (a + b) / 2 - i;
			row[i] += (float)(d - d * mid);
			row[i + 1] += (float)(d * mid);
			j = i + 1;
		}
		else
		{
			const double s = 1 / (b - a), f = a - i, a0 = .5 * s * (1 - f) * (1 - f), g = b - j + 1, am = .5 * s * g * g;
			row[i] += (float)(d * a0);
			if (j == i + 2)
				row[i + 1] += (float)(d * (1 - a0 - am));
			else
			{
				const double a1 = s * (1.5 - f);
				int k;
				row[i + 1] += (float)(d * (a1 - a0));
				for (k = i + 2; k < j - 1; k++)
					row[k] += (float)(d * s);
				row[j - 1] += (float)(d * (1 - (a1 + (j - i - 3) * s) - am));
			}
			row[j] += (float)(d * am);
		}
		if (i < c->lo[y])
			c->lo[y] = i;
		if (j > c->hi[y])
			c->hi[y] = j;
	}
}

void ecad_cover_polygon(EcadCover *c, const double *xy, size_t n, double share)
{
	double low = xy[1], high = xy[1];
	size_t i;
	int y, last;
	if (n < 3)
		return;
	for (i = 0; i < n; i++)
	{
		const size_t k = i + 1 < n ? i + 1 : 0;
		edge(c, xy[2 * i], xy[2 * i + 1], xy[2 * k], xy[2 * k + 1]);
		low = xy[2 * i + 1] < low ? xy[2 * i + 1] : low;
		high = xy[2 * i + 1] > high ? xy[2 * i + 1] : high;
	}
	last = high >= c->h ? c->h - 1 : (int)high;
	for (y = low > 0 ? (int)low : 0; y <= last; y++)
	{
		float *a = c->acc + (size_t)y * (c->w + 2), *s = c->sum + (size_t)y * c->w, v = 0;
		int x;
		for (x = c->lo[y]; x <= c->hi[y]; x++)
		{
			float t;
			v += a[x];
			a[x] = 0;
			t = v < 0 ? -v : v;
			if (x < c->w && t > 1e-5f)
			{
				t = s[x] + (t > 1 ? 1 : t) * (float)share;
				s[x] = t > 1 ? 1 : t;
			}
		}
		c->lo[y] = c->w + 2;
		c->hi[y] = -1;
	}
}

void ecad_cover_rect(EcadCover *c, double x0, double y0, double x1, double y1, double share)
{
	int x, y, i, j;
	x0 = x0 < 0 ? 0 : x0;
	y0 = y0 < 0 ? 0 : y0;
	x1 = x1 > c->w ? c->w : x1;
	y1 = y1 > c->h ? c->h : y1;
	if (!(x1 > x0) || !(y1 > y0))
		return;
	i = (int)x0;
	j = (int)ceil(x1);
	for (y = (int)y0; y < y1; y++)
	{
		float *s = c->sum + (size_t)y * c->w;
		const double dy = ((y + 1 < y1 ? y + 1 : y1) - (y > y0 ? y : y0)) * share;
		for (x = i; x < j; x++)
		{
			const double t = s[x] + dy * ((x + 1 < x1 ? x + 1 : x1) - (x > x0 ? x : x0));
			s[x] = t > 1 ? 1 : (float)t;
		}
	}
}
