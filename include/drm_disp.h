/*
 * drm_disp.h - DRM/KMS dumb-buffer display backend.
 *
 * Opens the DRM device, enumerates the connected panel + crtc at runtime,
 * allocates a single dumb framebuffer mapped into userspace, and pushes
 * updates to command-mode panels via DIRTYFB.
 *
 * SPDX-License-Identifier: MIT
 */
#ifndef ZWRT_DEVUI_DRM_DISP_H
#define ZWRT_DEVUI_DRM_DISP_H

#include <stdint.h>

typedef struct {
    int       fd;             /* /dev/dri/cardN */
    uint16_t *fb;             /* mmap'd RGB565 scanout buffer */
    int       width;          /* visible width  (px) */
    int       height;         /* visible height (px) */
    int       pitch;          /* bytes per row */
    int       pitch_px;       /* uint16_t per row (pitch / 2) */
    uint32_t  fb_id;
    uint32_t  crtc_id;
    uint32_t  connector_id;
    uint64_t  map_size;
    uint16_t *shadow;         /* copy of what the panel shows (drm_disp_present) */
    int       rot180;         /* panel mounted upside down: logical (x, y) is fb
                                 (w-1-x, h-1-y). Set by the UI after init. */
} drm_disp_t;

/* Returns 0 on success, negative errno-style code on failure. */
int  drm_disp_init(drm_disp_t *d);

/* Push the given rectangle (inclusive coords, framebuffer space) to the panel.
 * 0: sent; -1: DIRTYFB refused (other than not implemented); 1: it took 300 ms
 * or more - the U60's QPIC driver logs "qpic_lcdc_send_pkt_bam timeout" after
 * 400 ms and still answers 0 (its send result is dropped), so the time is the
 * only sign that the frame may not have reached the panel. */
int  drm_disp_dirty(drm_disp_t *d, int x1, int y1, int x2, int y2);

/* Push the rows within [y1, y2] that differ from what the panel shows, and
 * nothing at all when the frame is unchanged (on the U60 each DIRTYFB costs a
 * full ~30 ms panel transfer whatever the clip). */
void drm_disp_present(drm_disp_t *d, int y1, int y2);

/* Panel power through the connector's DPMS property: on = 1 wakes it, 0 puts it
 * to sleep.  Returns 0 when set, negative when the connector has no DPMS
 * property or the driver refused. */
int  drm_disp_dpms(drm_disp_t *d, int on);

void drm_disp_close(drm_disp_t *d);

#endif /* ZWRT_DEVUI_DRM_DISP_H */
