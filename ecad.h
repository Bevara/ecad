/*
 *  Drawings of electronics to a picture: the masks of a chip (GDSII, OASIS), the
 *  layers and the drills of a printed circuit board (Gerber, Excellon).
 *
 *  None of the ecad_*.c files depends on GPAC or emscripten, so they can be
 *  compiled natively and checked against another implementation.
 */

#ifndef _ECAD_H_
#define _ECAD_H_

#include <stddef.h>
#include <stdint.h>

#define ECAD_SIDE 2048               /* the longest side of the picture */
#define ECAD_LEAST_SIDE 64
#define ECAD_MARGIN 24
#define ECAD_WIDTH 2048              /* announced before the file is read */
#define ECAD_HEIGHT 1536

#define ECAD_EXTENSIONS "gds|gds2|gds.gz|oas|oas.gz|gbr|ger|gtl|gbl|gts|gto|gbo|gtp|gbp|gko|gm1|pho|art|drl|xln|exc"

#define ECAD_OK             0
#define ECAD_ERR_MEMORY     -1
#define ECAD_ERR_BITSTREAM  -2       /* not a drawing, or a damaged one */
#define ECAD_ERR_VARIANT    -3       /* a variant of the format not handled here */
#define ECAD_ERR_EMPTY      -4       /* nothing to draw */

typedef struct
{
	unsigned int w, h;
	unsigned char *rgb;              /* malloc()'d */
	int partial;                     /* too large: some of it is left out */
} EcadPicture;

typedef enum { ECAD_NONE = 0, ECAD_GDS, ECAD_OASIS, ECAD_GERBER, ECAD_DRILL, ECAD_GZIP } EcadKind;

/* What the first bytes of a file are. */
EcadKind ecad_kind(const unsigned char *data, size_t size);
/* ext may be NULL: it only chooses the colours of a layer of a board. */
int ecad_draw(const unsigned char *data, size_t size, const char *ext, EcadPicture *pic);

/* ---- what the files share ---- */

/* Makes room for n more items; 0 when out of memory. */
int ecad_grow(void *array, size_t *cap, size_t count, size_t more, size_t item);

/* The shares of the pixels that shapes cover. */
typedef struct
{
	int w, h;
	float *sum;                      /* w x h, 0 to 1 once ecad_cover_get() is called */
	float *acc;                      /* one shape at a time, w + 2 per row */
	int *lo, *hi;
} EcadCover;

/* llround(), which not every host of the module has. */
int64_t ecad_round(double v);
int ecad_cover_init(EcadCover *c, int w, int h);
void ecad_cover_free(EcadCover *c);
/* Coordinates in pixels, x and y in turn; share is how dense the shape is. */
void ecad_cover_polygon(EcadCover *c, const double *xy, size_t n, double share);
void ecad_cover_rect(EcadCover *c, double x0, double y0, double x1, double y1, double share);

/* ---- chips ---- */

typedef struct
{
	uint32_t first, n;               /* points of EcadLayout.xy: 2 for a rectangle */
	uint32_t layer;                  /* index in EcadLayout.layers */
	uint32_t rep;                    /* index in EcadLayout.reps, 0 for once */
	int hair;                        /* a line without a width */
} EcadPoly;

typedef struct
{
	uint32_t cell;                   /* a name, then a cell once they are resolved */
	uint32_t rep;
	double x, y, mag, angle;         /* degrees */
	int flip;                        /* about the x axis, before the rotation */
} EcadRef;

typedef struct
{
	uint32_t n, m;                   /* n x m copies, at i a + j b */
	int32_t ax, ay, bx, by;
	uint32_t first;                  /* or n places in EcadLayout.places, when m is 0 */
	double box[4];                   /* of the places, once the layout is finished */
} EcadRep;

typedef struct
{
	uint32_t layer;
	double area, box[4];             /* of what is drawn on this layer: x0 y0 x1 y1 */
} EcadStat;

typedef struct
{
	uint32_t name;
	size_t poly, npoly, ref, nref;
	EcadStat *stat;                  /* by increasing layer */
	uint32_t nstat;
	int state, used;                 /* 1 while its content is measured, 2 after */
	double shapes;                   /* with all the copies */
} EcadCell;

typedef struct
{
	size_t text, length;
	uint32_t cell;                   /* + 1; 0 when no cell has this name */
} EcadName;

#define ECAD_BY_NUMBER 0x80000000u   /* in EcadRef.cell: an OASIS reference number */

typedef struct
{
	int32_t *xy;           size_t nxy, cxy;
	EcadPoly *poly;        size_t npoly, cpoly;
	EcadRef *ref;          size_t nref, cref;
	EcadRep *reps;         size_t nreps, creps;
	int32_t *places;       size_t nplaces, cplaces;
	EcadCell *cell;        size_t ncell, ccell;
	uint64_t *layers;      size_t nlayers, clayers;   /* layer << 32 | datatype */
	EcadName *name;        size_t nname, cname;
	char *text;            size_t ntext, ctext;
	uint32_t *hash;        size_t nhash;              /* of the names */
	struct { uint32_t number, name; } *number; size_t nnumber, cnumber;
	size_t last_layer;
} EcadLayout;

int ecad_layout_init(EcadLayout *l);
void ecad_layout_free(EcadLayout *l);
/* These return -1 when out of memory. */
int64_t ecad_name(EcadLayout *l, const char *s, size_t n);
int64_t ecad_layer(EcadLayout *l, uint32_t layer, uint32_t datatype);
int ecad_cell_begin(EcadLayout *l, uint32_t name);
/* The points are kept as they are; four that make an upright rectangle become two. */
int ecad_add_polygon(EcadLayout *l, uint32_t layer, const int64_t *xy, size_t n, uint32_t rep, int hair);
/* A path of the given width; the ends go further by begin and end, or are round. */
int ecad_add_path(EcadLayout *l, uint32_t layer, const int64_t *xy, size_t n, double half, double begin, double end, int round, uint32_t rep);
int ecad_add_ref(EcadLayout *l, const EcadRef *r);
/* Finds the cells that the references name, and measures all of them. */
int ecad_layout_finish(EcadLayout *l);
int64_t ecad_layout_top(const EcadLayout *l);
int ecad_layout_draw(EcadLayout *l, EcadPicture *pic);

int ecad_read_gds(EcadLayout *l, const unsigned char *data, size_t size);
int ecad_read_oasis(EcadLayout *l, const unsigned char *data, size_t size);

/* ---- boards ---- */

int ecad_draw_gerber(const unsigned char *data, size_t size, const char *ext, EcadPicture *pic);
int ecad_draw_drill(const unsigned char *data, size_t size, EcadPicture *pic);

/* Raw deflate or gzip into a new block; NULL if damaged or larger than most. */
unsigned char *ecad_inflate(const unsigned char *in, size_t in_size, int gzip, size_t most, size_t *size);

#endif
