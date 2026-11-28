// SPDX-License-Identifier: GPL-2.0-only
/* Copyright (c) 2015-2018, The Linux Foundation. All rights reserved.
 */

#include <drm/drm_managed.h>

#include "dpu_hwio.h"
#include "dpu_hw_catalog.h"
#include "dpu_hw_lm.h"
#include "dpu_hw_dspp.h"
#include "dpu_kms.h"


/* DSPP_PCC */
#define PCC_EN BIT(0)
#define PCC_DIS 0
#define PCC_RED_R_OFF 0x10
#define PCC_RED_G_OFF 0x1C
#define PCC_RED_B_OFF 0x28
#define PCC_GREEN_R_OFF 0x14
#define PCC_GREEN_G_OFF 0x20
#define PCC_GREEN_B_OFF 0x2C
#define PCC_BLUE_R_OFF 0x18
#define PCC_BLUE_G_OFF 0x24
#define PCC_BLUE_B_OFF 0x30

/* DSPP_GC */
#define GC_EN BIT(0)
#define GC_DIS 0
#define GC_8B_ROUND_EN BIT(1)
#define GC_LUT_SWAP_OFF 0x1c
#define GC_C0_OFF 0x4
#define GC_C1_OFF 0xc
#define GC_C2_OFF 0x14
#define GC_C0_INDEX_OFF 0x8
#define GC_C1_INDEX_OFF 0x10
#define GC_C2_INDEX_OFF 0x18

static void dpu_setup_dspp_pcc(struct dpu_hw_dspp *ctx,
		struct dpu_hw_pcc_cfg *cfg)
{

	u32 base;

	if (!ctx) {
		DRM_ERROR("invalid ctx %p\n", ctx);
		return;
	}

	base = ctx->cap->sblk->pcc.base;

	if (!base) {
		DRM_ERROR("invalid ctx %p pcc base 0x%x\n", ctx, base);
		return;
	}

	if (!cfg) {
		DRM_DEBUG_DRIVER("disable pcc feature\n");
		DPU_REG_WRITE(&ctx->hw, base, PCC_DIS);
		return;
	}

	DPU_REG_WRITE(&ctx->hw, base + PCC_RED_R_OFF, cfg->r.r);
	DPU_REG_WRITE(&ctx->hw, base + PCC_RED_G_OFF, cfg->r.g);
	DPU_REG_WRITE(&ctx->hw, base + PCC_RED_B_OFF, cfg->r.b);

	DPU_REG_WRITE(&ctx->hw, base + PCC_GREEN_R_OFF, cfg->g.r);
	DPU_REG_WRITE(&ctx->hw, base + PCC_GREEN_G_OFF, cfg->g.g);
	DPU_REG_WRITE(&ctx->hw, base + PCC_GREEN_B_OFF, cfg->g.b);

	DPU_REG_WRITE(&ctx->hw, base + PCC_BLUE_R_OFF, cfg->b.r);
	DPU_REG_WRITE(&ctx->hw, base + PCC_BLUE_G_OFF, cfg->b.g);
	DPU_REG_WRITE(&ctx->hw, base + PCC_BLUE_B_OFF, cfg->b.b);

	DPU_REG_WRITE(&ctx->hw, base, PCC_EN);
}

static void dpu_setup_dspp_gc(struct dpu_hw_dspp *ctx,
		struct dpu_hw_gc_lut *gc_lut)
{
	int i = 0;
	u32 base, reg;

	if (!ctx) {
		DRM_ERROR("invalid ctx\n");
		return;
	}

	base = ctx->cap->sblk->gc.base;

	if (!base) {
		DRM_ERROR("invalid ctx %p gc base\n", ctx);
		return;
	}

	if (!gc_lut) {
		DRM_DEBUG_DRIVER("disable gc feature\n");
		DPU_REG_WRITE(&ctx->hw, base, GC_DIS);
		return;
	}

	DPU_REG_WRITE(&ctx->hw, base + GC_C0_INDEX_OFF, 0);
	DPU_REG_WRITE(&ctx->hw, base + GC_C1_INDEX_OFF, 0);
	DPU_REG_WRITE(&ctx->hw, base + GC_C2_INDEX_OFF, 0);

	for (i = 0; i < PGC_TBL_LEN; i++) {
		DPU_REG_WRITE(&ctx->hw, base + GC_C0_OFF, gc_lut->c0[i]);
		DPU_REG_WRITE(&ctx->hw, base + GC_C1_OFF, gc_lut->c1[i]);
		DPU_REG_WRITE(&ctx->hw, base + GC_C2_OFF, gc_lut->c2[i]);
	}

	DPU_REG_WRITE(&ctx->hw, base + GC_LUT_SWAP_OFF, BIT(0));

	reg = GC_EN | ((gc_lut->flags & PGC_8B_ROUND) ? GC_8B_ROUND_EN : 0);
	DPU_REG_WRITE(&ctx->hw, base, reg);
}

/*
 * DSPP_IGC (v4, v5): opcode register at +0x4, enable bit 8. The table
 * travels over the LUT bus as 257 samples at i / 256 of three 16-bit values
 * in G, B, R order (the block's c0, c1, c2); v4 takes 12 bits MSB aligned,
 * v5 all 16. The order is hardware-measured.
 */
#define IGC_OPCODE_OFF		0x4
#define IGC_EN			BIT(8)
#define IGC_V4_MASK		0xfff0
#define IGC_SAMPLES		257
#define IGC_BEAT		(DPU_LUTBUS_IGC_TRANS_SIZE * sizeof(u32))
#define IGC_LEN			roundup(IGC_SAMPLES * 3 * sizeof(u16), IGC_BEAT)
#define IGC_BUF_SIZE		(IGC_LEN + 16 * sizeof(u32))

static u16 lut_chan(const struct drm_color_lut *e, int chan)
{
	return chan == 0 ? e->red : chan == 1 ? e->green : e->blue;
}

/* sample i of the hardware table sits at i / 256, DEGAMMA_LUT entry i at i / 255 */
static u16 igc_sample(const struct drm_color_lut *lut, int i, int chan)
{
	int pos = i * (DPU_DEGAMMA_LUT_SIZE - 1);
	int idx = pos / (IGC_SAMPLES - 1);
	int frac = pos % (IGC_SAMPLES - 1);
	int a = lut_chan(&lut[idx], chan);
	int b = lut_chan(&lut[min(idx + 1, DPU_DEGAMMA_LUT_SIZE - 1)], chan);

	return (a * (IGC_SAMPLES - 1 - frac) + b * frac + (IGC_SAMPLES - 1) / 2) /
	       (IGC_SAMPLES - 1);
}

static int dpu_setup_dspp_igc(struct dpu_hw_dspp *ctx, const struct drm_color_lut *lut,
			      int ctl_idx)
{
	struct dpu_reg_dma_buf *buf = &ctx->igc_buf;
	u32 base = ctx->cap->sblk->igc.base;
	u16 mask = ctx->cap->sblk->igc.version >= 0x50000 ? 0xffff : IGC_V4_MASK;
	__le16 *data;
	int i, j, ret;

	if (!ctx->reg_dma || !buf->vaddr || !base)
		return -EOPNOTSUPP;

	ret = dpu_reg_dma_buf_begin(ctx->reg_dma, buf);
	if (ret)
		return ret;
	ret = dpu_reg_dma_decode_sel(ctx->reg_dma, buf, DPU_REG_DMA_SEL_DSPP(ctx->idx - DSPP_0));
	if (ret)
		return ret;

	if (!lut) {
		ret = dpu_reg_dma_single_write(buf, base + IGC_OPCODE_OFF, 0);
		return ret ? ret : dpu_reg_dma_kick_off_sb(ctx->reg_dma, ctl_idx, buf);
	}

	data = dpu_reg_dma_lut_reserve(buf, DPU_LUTBUS_BLOCK_IGC, DPU_LUTBUS_IGC_TRANS_SIZE,
				       IGC_LEN);
	if (!data)
		return -ENOSPC;

	for (i = 0, j = 0; i < IGC_SAMPLES; i++) {
		data[j++] = cpu_to_le16(igc_sample(lut, i, 1) & mask);
		data[j++] = cpu_to_le16(igc_sample(lut, i, 2) & mask);
		data[j++] = cpu_to_le16(igc_sample(lut, i, 0) & mask);
	}

	ret = dpu_reg_dma_single_write(buf, base + IGC_OPCODE_OFF, IGC_EN);
	return ret ? ret : dpu_reg_dma_kick_off_sb(ctx->reg_dma, ctl_idx, buf);
}

/*
 * DSPP_GAMUT (v4.3): opmode at +0x0 (mode 17 = 0 << 2, enable bit 0). The
 * 17^3 grid lives in four tables of 1229 entries, interleaved entry by
 * entry over the LUT bus, which is the same as streaming the nodes in
 * drm_color_lut order (red fastest, blue slowest). Each node is three
 * 16-bit values (R, G, B), 12 bits MSB aligned, trans size 6. The node
 * order and component order are hardware-measured, not documented.
 */
#define GAMUT_V43_MODE17_EN	BIT(0)
#define GAMUT_V43_TBL_NUM	4
#define GAMUT_V43_TBL_LEN	1229
#define GAMUT_V43_BEAT		(DPU_LUTBUS_GAMUT_TRANS_SIZE * sizeof(u32))
#define GAMUT_V43_LEN		roundup(GAMUT_V43_TBL_NUM * GAMUT_V43_TBL_LEN * 3 * sizeof(u16), \
				       GAMUT_V43_BEAT)
#define GAMUT_V43_BUF_SIZE	(GAMUT_V43_LEN + 16 * sizeof(u32))

static int dpu_setup_dspp_gamut(struct dpu_hw_dspp *ctx, const struct drm_color_lut *lut,
				int ctl_idx)
{
	struct dpu_reg_dma_buf *buf = &ctx->gamut_buf;
	u32 base = ctx->cap->sblk->gamut.base;
	__le16 *data;
	int n, k, ret;

	if (!ctx->reg_dma || !buf->vaddr || !base)
		return -EOPNOTSUPP;

	ret = dpu_reg_dma_buf_begin(ctx->reg_dma, buf);
	if (ret)
		return ret;
	ret = dpu_reg_dma_decode_sel(ctx->reg_dma, buf, DPU_REG_DMA_SEL_DSPP(ctx->idx - DSPP_0));
	if (ret)
		return ret;

	if (!lut) {
		ret = dpu_reg_dma_single_write(buf, base, 0);
		return ret ? ret : dpu_reg_dma_kick_off_sb(ctx->reg_dma, ctl_idx, buf);
	}

	data = dpu_reg_dma_lut_reserve(buf, DPU_LUTBUS_BLOCK_GAMUT, DPU_LUTBUS_GAMUT_TRANS_SIZE,
				       GAMUT_V43_LEN);
	if (!data)
		return -ENOSPC;

	for (n = 0, k = 0; n < DPU_GAMUT_3D_SIZE; n++) {
		data[k++] = cpu_to_le16(drm_color_lut_extract(lut[n].red, 12) << 4);
		data[k++] = cpu_to_le16(drm_color_lut_extract(lut[n].green, 12) << 4);
		data[k++] = cpu_to_le16(drm_color_lut_extract(lut[n].blue, 12) << 4);
	}

	ret = dpu_reg_dma_single_write(buf, base, GAMUT_V43_MODE17_EN);
	return ret ? ret : dpu_reg_dma_kick_off_sb(ctx->reg_dma, ctl_idx, buf);
}

int dpu_hw_dspp_set_reg_dma(struct dpu_hw_dspp *ctx, struct dpu_reg_dma *reg_dma)
{
	int ret;

	/* only the block revisions whose LUT bus format is known */
	if (ctx->cap->sblk->igc.base &&
	    (ctx->cap->sblk->igc.version == 0x40000 || ctx->cap->sblk->igc.version == 0x50000)) {
		ret = dpu_reg_dma_buf_alloc(reg_dma, &ctx->igc_buf, IGC_BUF_SIZE);
		if (ret)
			return ret;
		ctx->ops.setup_igc = dpu_setup_dspp_igc;
	}
	if (ctx->cap->sblk->gamut.base && ctx->cap->sblk->gamut.version == 0x40003) {
		ret = dpu_reg_dma_buf_alloc(reg_dma, &ctx->gamut_buf, GAMUT_V43_BUF_SIZE);
		if (ret) {
			dpu_reg_dma_buf_free(reg_dma, &ctx->igc_buf);
			ctx->ops.setup_igc = NULL;
			return ret;
		}
		ctx->ops.setup_gamut = dpu_setup_dspp_gamut;
	}
	ctx->reg_dma = reg_dma;
	return 0;
}

/* the IGC and gamut updates are queued as one batch: wait for all of it or none */
int dpu_hw_dspp_reg_dma_wait(struct dpu_hw_dspp *ctx, int ctl_idx)
{
	int ret;

	if (!ctx->reg_dma)
		return 0;
	ret = dpu_reg_dma_buf_wait(ctx->reg_dma, &ctx->igc_buf);
	if (!ret)
		ret = dpu_reg_dma_buf_wait(ctx->reg_dma, &ctx->gamut_buf);
	if (!ret && ctl_idx >= CTL_0 && ctl_idx < CTL_MAX)
		ret = dpu_reg_dma_buf_wait(ctx->reg_dma, &ctx->reg_dma->last_cmd[ctl_idx]);
	return ret;
}

void dpu_hw_dspp_reg_dma_resume(struct dpu_hw_dspp *ctx)
{
	ctx->igc_buf.ctl_idx = 0;
	ctx->gamut_buf.ctl_idx = 0;
}

void dpu_hw_dspp_clear_reg_dma(struct dpu_hw_dspp *ctx)
{
	if (!ctx->reg_dma)
		return;

	dpu_reg_dma_buf_free(ctx->reg_dma, &ctx->igc_buf);
	dpu_reg_dma_buf_free(ctx->reg_dma, &ctx->gamut_buf);
	ctx->ops.setup_igc = NULL;
	ctx->ops.setup_gamut = NULL;
	ctx->reg_dma = NULL;
}

/**
 * dpu_hw_dspp_init() - Initializes the DSPP hw driver object.
 * should be called once before accessing every DSPP.
 * @dev:  Corresponding device for devres management
 * @cfg:  DSPP catalog entry for which driver object is required
 * @addr: Mapped register io address of MDP
 * Return: pointer to structure or ERR_PTR
 */
struct dpu_hw_dspp *dpu_hw_dspp_init(struct drm_device *dev,
				     const struct dpu_dspp_cfg *cfg,
				     void __iomem *addr)
{
	struct dpu_hw_dspp *c;

	if (!addr)
		return ERR_PTR(-EINVAL);

	c = drmm_kzalloc(dev, sizeof(*c), GFP_KERNEL);
	if (!c)
		return ERR_PTR(-ENOMEM);

	c->hw.blk_addr = addr + cfg->base;
	c->hw.log_mask = DPU_DBG_MASK_DSPP;

	/* Assign ops */
	c->idx = cfg->id;
	c->cap = cfg;
	if (c->cap->sblk->pcc.base)
		c->ops.setup_pcc = dpu_setup_dspp_pcc;
	if (c->cap->sblk->gc.base)
		c->ops.setup_gc = dpu_setup_dspp_gc;

	return c;
}
