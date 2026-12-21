/*
 * SPDX-License-Identifier: Apache-2.0
 * Copyright (c) 2026 The VexelUI Authors
 *
 * vexel/print.h -- Layer 1 printing (part of vexel-window).
 *
 * A print job takes pages as RGBA images (render them with any canvas, e.g.
 * a headless software vx_canvas at the job's resolution) and sends them to
 * a printer or writes them to a PDF file:
 *
 *                 Windows                         Linux
 *   printers      EnumPrintersW                   CUPS: lpstat -e / -d
 *   print         GDI: StartDocW, StretchDIBits   a PDF of the pages, then
 *                 on the printer's DC             `lp -d <printer> -n <copies>`
 *   dialog        PrintDlgExW                     XDG Desktop Portal
 *                                                 PreparePrint (GNOME/KDE's own)
 *   PDF file      built-in writer (both systems; images Flate-compressed)
 *
 *     vx_print_job_desc d = {sizeof d};
 *     d.title = "Report"; d.output_file = "report.pdf"; d.dpi = 150;
 *     vx_print_job *job; vx_print_job_create(&d, &job);
 *     vx_print_job_add_page(job, rgba, w, h, w * 4);  // vx_print_page_pixels(&d, ...)
 *     vx_print_job_submit(job, on_done, NULL);        // job is consumed
 *
 * Callbacks run on the UI thread from vx_poll_events() / vx_wait_events().
 * Sending to a printer and writing the PDF run on a helper thread, so the
 * UI keeps painting. VEXEL_PRINT_BACKEND=none makes every printer call
 * report VX_ERROR_UNSUPPORTED (PDF files still work): tests use it so
 * nothing reaches a real printer.
 */
#ifndef VEXEL_PRINT_H
#define VEXEL_PRINT_H

#include "vexel/base.h"
#include "vexel/window.h"

typedef struct vx_print_job vx_print_job;

/* Common paper sizes in millimetres (portrait). */
#define VX_PAPER_A4_WIDTH_MM 210.0f
#define VX_PAPER_A4_HEIGHT_MM 297.0f
#define VX_PAPER_LETTER_WIDTH_MM 215.9f
#define VX_PAPER_LETTER_HEIGHT_MM 279.4f

enum vx_print_flags {
    VX_PRINT_LANDSCAPE = 1U << 0, /* swap the paper's width and height */
    VX_PRINT_GRAYSCALE = 1U << 1  /* ask the printer for monochrome */
};

typedef struct vx_print_job_desc {
    uint32_t struct_size;    /* sizeof(vx_print_job_desc) */
    const char *title;       /* UTF-8 document name (the printer queue, PDF Title) */
    const char *printer;     /* UTF-8 printer name; NULL or "" = the default printer */
    const char *output_file; /* UTF-8 path: write a PDF there instead of printing */
    float paper_width_mm;    /* <= 0: A4, or Letter where that is the custom */
    float paper_height_mm;
    float dpi;               /* resolution of the page images, 72..1200; 0 = 150 */
    uint32_t copies;         /* 0 = 1 */
    uint32_t flags;          /* enum vx_print_flags */
} vx_print_job_desc;

/* Size of a page image in pixels for `desc` (paper, landscape, dpi): render
 * pages at this size so they fill the paper. */
typedef struct vx_print_page_size {
    int32_t width_px;
    int32_t height_px;
    float width_mm;
    float height_mm;
    float dpi;
} vx_print_page_size;

/* Called once per printer, default first. */
typedef void (*vx_printer_fn)(const char *name_utf8, bool is_default, void *userdata);

/* A job ended: VX_OK (sent to the printer's queue, or the PDF written),
 * VX_ERROR_CANCELLED, or an error. `detail` says what happened in words
 * ("sent to Office (lp)", "report.pdf: 3 pages"). */
typedef void (*vx_print_done_fn)(vx_result status, const char *detail_utf8, void *userdata);

/* The print dialog was answered (vx_print_dialog_show): on VX_OK `desc`
 * holds the printer, copies and orientation picked (strings valid during
 * the call), `first_page` / `last_page` the page range (1-based; 0 = all). */
typedef void (*vx_print_dialog_fn)(vx_result status, const vx_print_job_desc *desc, uint32_t first_page,
                                   uint32_t last_page, void *userdata);

typedef struct vx_print_dialog_desc {
    uint32_t struct_size;  /* sizeof(vx_print_dialog_desc) */
    vx_window *parent;     /* may be NULL */
    const char *title;     /* UTF-8 document name */
    uint32_t page_count;   /* pages in the document (the range's upper bound) */
    vx_print_job_desc initial; /* printer, copies, flags to start from */
} vx_print_dialog_desc;

VX_EXTERN_C_BEGIN

/* The printers this machine knows, synchronously (EnumPrintersW, or
 * `lpstat`, which can take a moment with network printers). VX_OK with no
 * call at all when there are none; VX_ERROR_UNSUPPORTED without a print
 * system (no CUPS, or VEXEL_PRINT_BACKEND=none). */
VX_WINDOW_API vx_result vx_print_enumerate_printers(vx_printer_fn callback, void *userdata);

VX_WINDOW_API vx_result vx_print_page_pixels(const vx_print_job_desc *desc, vx_print_page_size *out_size);

VX_WINDOW_API vx_result vx_print_job_create(const vx_print_job_desc *desc, vx_print_job **out_job);
/* Copies `width` x `height` RGBA8 pixels (straight alpha over white,
 * `stride` bytes per row). Pages smaller than the paper are centered. */
VX_WINDOW_API vx_result vx_print_job_add_page(vx_print_job *job, const void *rgba, int32_t width, int32_t height,
                                              int32_t stride);
VX_WINDOW_API uint32_t vx_print_job_page_count(const vx_print_job *job);
/* Start printing (or writing the PDF) on a helper thread; `done` runs once
 * on the UI thread. The job is consumed: do not use it again. A job with
 * no pages reports VX_ERROR_INVALID_STATE. */
VX_WINDOW_API vx_result vx_print_job_submit(vx_print_job *job, vx_print_done_fn done, void *userdata);
/* Discard a job that was not submitted. */
VX_WINDOW_API void vx_print_job_destroy(vx_print_job *job);

/* Write the pages of `job` to `path` as PDF now, synchronously (tests,
 * export). The job stays usable. */
VX_WINDOW_API vx_result vx_print_job_write_pdf(const vx_print_job *job, const char *path_utf8);

/* The platform's print dialog (PrintDlgExW; the portal's PreparePrint).
 * VX_ERROR_UNSUPPORTED (as the callback's status) where there is none:
 * Framework mode then uses its own print preview window. */
VX_WINDOW_API vx_result vx_print_dialog_show(const vx_print_dialog_desc *desc, vx_print_dialog_fn callback,
                                             void *userdata);

VX_EXTERN_C_END

#endif /* VEXEL_PRINT_H */
