/*
 *			GPAC - Multimedia Framework C SDK
 *
 *  This file is part of GPAC / electronic drawing filter.
 *
 *  Takes a whole drawing, of a chip or of a board, and outputs it as one raw RGB
 *  frame. The readers and the painters (ecad*.c) have no GPAC dependency.
 */

#include <gpac/filters.h>
#include <gpac/constants.h>
#include <stdlib.h>
#include <string.h>

#include "ecad.h"

typedef struct
{
	GF_FilterPid *ipid, *opid;
} GF_EcadCtx;

static void ecaddec_set_size(GF_FilterPid *opid, u32 width, u32 height)
{
	gf_filter_pid_set_property(opid, GF_PROP_PID_WIDTH, &PROP_UINT(width));
	gf_filter_pid_set_property(opid, GF_PROP_PID_HEIGHT, &PROP_UINT(height));
	gf_filter_pid_set_property(opid, GF_PROP_PID_STRIDE, &PROP_UINT(width * 3));
}

static GF_Err ecaddec_configure_pid(GF_Filter *filter, GF_FilterPid *pid, Bool is_remove)
{
	GF_EcadCtx *ctx = (GF_EcadCtx *)gf_filter_get_udta(filter);

	if (is_remove)
	{
		if (ctx->opid)
		{
			gf_filter_pid_remove(ctx->opid);
			ctx->opid = NULL;
		}
		ctx->ipid = NULL;
		return GF_OK;
	}
	if (!gf_filter_pid_check_caps(pid))
		return GF_NOT_SUPPORTED;

	ctx->ipid = pid;
	gf_filter_pid_set_framing_mode(pid, GF_TRUE);

	if (!ctx->opid)
		ctx->opid = gf_filter_pid_new(filter);

	gf_filter_pid_set_property(ctx->opid, GF_PROP_PID_STREAM_TYPE, &PROP_UINT(GF_STREAM_VISUAL));
	gf_filter_pid_set_property(ctx->opid, GF_PROP_PID_CODECID, &PROP_UINT(GF_CODECID_RAW));
	gf_filter_pid_set_property(ctx->opid, GF_PROP_PID_PIXFMT, &PROP_UINT(GF_PIXEL_RGB));
	/* its real size is known once it is drawn: the graph is resolved from this one */
	ecaddec_set_size(ctx->opid, ECAD_WIDTH, ECAD_HEIGHT);

	return GF_OK;
}

static GF_Err ecaddec_error(int status)
{
	switch (status)
	{
	case ECAD_ERR_MEMORY:
		GF_LOG(GF_LOG_ERROR, GF_LOG_CODEC, ("[EcadDec] Not enough memory for this drawing\n"));
		return GF_OUT_OF_MEM;
	case ECAD_ERR_EMPTY:
		GF_LOG(GF_LOG_ERROR, GF_LOG_CODEC, ("[EcadDec] Nothing to draw in this file\n"));
		return GF_NOT_SUPPORTED;
	default:
		GF_LOG(GF_LOG_ERROR, GF_LOG_CODEC, ("[EcadDec] Not a GDSII, OASIS, Gerber or Excellon file, or a damaged one\n"));
		return GF_NON_COMPLIANT_BITSTREAM;
	}
}

static GF_Err ecaddec_process(GF_Filter *filter)
{
	GF_FilterPacket *pck, *dst_pck;
	const u8 *data;
	u8 *output;
	u32 size;
	EcadPicture pic;
	int status;
	const GF_PropertyValue *ext;
	GF_EcadCtx *ctx = (GF_EcadCtx *)gf_filter_get_udta(filter);

	pck = gf_filter_pid_get_packet(ctx->ipid);
	if (!pck)
	{
		if (gf_filter_pid_is_eos(ctx->ipid))
		{
			gf_filter_pid_set_eos(ctx->opid);
			return GF_EOS;
		}
		return GF_OK;
	}
	data = gf_filter_pck_get_data(pck, &size);
	if (!data)
	{
		gf_filter_pid_drop_packet(ctx->ipid);
		return GF_IO_ERR;
	}

	/* a file is one picture; what a board's layer is may only be in its extension */
	ext = gf_filter_pid_get_property(ctx->ipid, GF_PROP_PID_FILE_EXT);
	status = ecad_draw(data, size, ext ? ext->value.string : NULL, &pic);
	gf_filter_pid_drop_packet(ctx->ipid);
	if (status != ECAD_OK)
		return ecaddec_error(status);

	if (pic.partial)
		GF_LOG(GF_LOG_WARNING, GF_LOG_CODEC, ("[EcadDec] This drawing is too large, some of it is left out\n"));
	ecaddec_set_size(ctx->opid, pic.w, pic.h);

	dst_pck = gf_filter_pck_new_alloc(ctx->opid, pic.w * pic.h * 3, &output);
	if (!dst_pck)
	{
		free(pic.rgb);
		return GF_OUT_OF_MEM;
	}
	memcpy(output, pic.rgb, (size_t)pic.w * pic.h * 3);
	free(pic.rgb);

	gf_filter_pck_set_cts(dst_pck, 0);
	gf_filter_pck_set_sap(dst_pck, GF_FILTER_SAP_1);
	gf_filter_pck_send(dst_pck);

	gf_filter_pid_set_eos(ctx->opid);
	return GF_EOS;
}

/* Servers send drawings under many types, or none: the first bytes tell. */
static const char *ecaddec_probe_data(const u8 *data, u32 size, GF_FilterProbeScore *score)
{
	EcadKind kind = ecad_kind(data, size);
	if (kind == ECAD_GZIP)
	{
		/* its first bytes, inflated */
		size_t n = 0;
		u8 *head = ecad_inflate(data, size, 1, 64, &n);
		kind = head ? ecad_kind(head, n) : ECAD_NONE;
		free(head);
		if (kind == ECAD_GDS || kind == ECAD_OASIS)
		{
			*score = GF_FPROBE_EXT_MATCH;
			return kind == ECAD_GDS ? "gds.gz" : "oas.gz";
		}
		kind = ECAD_NONE;
	}
	*score = kind == ECAD_NONE ? GF_FPROBE_NOT_SUPPORTED : GF_FPROBE_SUPPORTED;
	switch (kind)
	{
	case ECAD_GDS: return "application/x-gdsii";
	case ECAD_OASIS: return "application/x-oasis";
	case ECAD_GERBER: return "application/vnd.gerber";
	case ECAD_DRILL: return "application/x-excellon";
	default: return NULL;
	}
}

static const GF_FilterCapability EcadDecCaps[] =
	{
		CAP_UINT(GF_CAPS_INPUT, GF_PROP_PID_STREAM_TYPE, GF_STREAM_FILE),
		CAP_STRING(GF_CAPS_INPUT, GF_PROP_PID_FILE_EXT, "gds|gds2|gds.gz|oas|oas.gz|gbr|ger|gtl|gbl|gts|gto|gbo|gtp|gbp|gko|gm1|pho|art|drl|xln|exc"),
		CAP_STRING(GF_CAPS_INPUT, GF_PROP_PID_MIME, "application/vnd.gerber|application/x-gdsii|application/x-oasis|application/x-excellon"),
		CAP_UINT(GF_CAPS_OUTPUT, GF_PROP_PID_STREAM_TYPE, GF_STREAM_VISUAL),
		CAP_UINT(GF_CAPS_OUTPUT, GF_PROP_PID_CODECID, GF_CODECID_RAW),
};

GF_FilterRegister EcadDecoderRegister = {
	.name = "ecaddec",
	GF_FS_SET_DESCRIPTION("electronic drawing decoder")
		GF_FS_SET_HELP("This filter draws the files that chips and printed circuit boards are made from, as one picture: the masks of a chip in GDSII or OASIS, all layers together; one layer of a board in Gerber; its holes in Excellon.")
			.private_size = sizeof(GF_EcadCtx),
	SETCAPS(EcadDecCaps),
	.configure_pid = ecaddec_configure_pid,
	.process = ecaddec_process,
	.probe_data = ecaddec_probe_data,
};

const GF_FilterRegister *EMSCRIPTEN_KEEPALIVE ecaddec_register(GF_FilterSession *session)
{
	return &EcadDecoderRegister;
}

#include "filter_register.h"
__attribute__((constructor))
void register_ecaddec(void) {
    gf_filter_auto_register("ecaddec", ecaddec_register);
}
