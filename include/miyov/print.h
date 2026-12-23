/*
 * SPDX-License-Identifier: Apache-2.0
 * Copyright (c) 2026 The MiyovUI Authors
 *
 * miyov/print.h -- Layer 1 printing (part of miyov-window).
 *
 * A print job takes pages as RGBA images (render them with any canvas, e.g.
 * a headless software mv_canvas at the job's resolution) and sends them to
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
 *     mv_print_job_desc d = {sizeof d};
 *     d.title = "Report"; d.output_file = "report.pdf"; d.dpi = 150;
 *     mv_print_job *job; mv_print_job_create(&d, &job);
 *     mv_print_job_add_page(job, rgba, w, h, w * 4);  // mv_print_page_pixels(&d, ...)
 *     mv_print_job_submit(job, on_done, NULL);        // job is consumed
 *
 * Callbacks run on the UI thread from mv_poll_events() / mv_wait_events().
 * Sending to a printer and writing the PDF run on a helper thread, so the
 * UI keeps painting. MIYOV_PRINT_BACKEND=none makes every printer call
 * report MV_ERROR_UNSUPPORTED (PDF files still work): tests use it so
 * nothing reaches a real printer.
 */
#ifndef MIYOV_PRINT_H
#define MIYOV_PRINT_H

#include "miyov/base.h"
#include "miyov/window.h"

typedef struct mv_print_job mv_print_job;

/* Common paper sizes in millimetres (portrait). */
#define MV_PAPER_A4_WIDTH_MM 210.0f
#define MV_PAPER_A4_HEIGHT_MM 297.0f
#define MV_PAPER_LETTER_WIDTH_MM 215.9f
#define MV_PAPER_LETTER_HEIGHT_MM 279.4f

enum mv_print_flags {
    MV_PRINT_LANDSCAPE = 1U << 0, /* swap the paper's width and height */
    MV_PRINT_GRAYSCALE = 1U << 1  /* ask the printer for monochrome */
};

typedef struct mv_print_job_desc {
    uint32_t struct_size;    /* sizeof(mv_print_job_desc) */
    const char *title;       /* UTF-8 document name (the printer queue, PDF Title) */
    const char *printer;     /* UTF-8 printer name; NULL or "" = the default printer */
    const char *output_file; /* UTF-8 path: write a PDF there instead of printing */
    float paper_width_mm;    /* <= 0: A4, or Letter where that is the custom */
    float paper_height_mm;
    float dpi;               /* resolution of the page images, 72..1200; 0 = 150 */
    uint32_t copies;         /* 0 = 1 */
    uint32_t flags;          /* enum mv_print_flags */
} mv_print_job_desc;

/* Size of a page image in pixels for `desc` (paper, landscape, dpi): render
 * pages at this size so they fill the paper. */
typedef struct mv_print_page_size {
    int32_t width_px;
    int32_t height_px;
    float width_mm;
    float height_mm;
    float dpi;
} mv_print_page_size;

/* Called once per printer, default first. */
typedef void (*mv_printer_fn)(const char *name_utf8, bool is_default, void *userdata);

/* A job ended: MV_OK (sent to the printer's queue, or the PDF written),
 * MV_ERROR_CANCELLED, or an error. `detail` says what happened in words
 * ("sent to Office (lp)", "report.pdf: 3 pages"). */
typedef void (*mv_print_done_fn)(mv_result status, const char *detail_utf8, void *userdata);

/* The print dialog was answered (mv_print_dialog_show): on MV_OK `desc`
 * holds the printer, copies and orientation picked (strings valid during
 * the call), `first_page` / `last_page` the page range (1-based; 0 = all). */
typedef void (*mv_print_dialog_fn)(mv_result status, const mv_print_job_desc *desc, uint32_t first_page,
                                   uint32_t last_page, void *userdata);

typedef struct mv_print_dialog_desc {
    uint32_t struct_size;  /* sizeof(mv_print_dialog_desc) */
    mv_window *parent;     /* may be NULL */
    const char *title;     /* UTF-8 document name */
    uint32_t page_count;   /* pages in the document (the range's upper bound) */
    const mv_print_job_desc *initial; /* printer, copies, flags to start from;
                              NULL = defaults. Copied */
} mv_print_dialog_desc;

MV_EXTERN_C_BEGIN

/* The printers this machine knows, synchronously (EnumPrintersW, or
 * `lpstat`, which can take a moment with network printers). MV_OK with no
 * call at all when there are none; MV_ERROR_UNSUPPORTED without a print
 * system (no CUPS, or MIYOV_PRINT_BACKEND=none). */
MV_WINDOW_API mv_result mv_print_enumerate_printers(mv_printer_fn callback, void *userdata);

MV_WINDOW_API mv_result mv_print_page_pixels(const mv_print_job_desc *desc, mv_print_page_size *out_size);

MV_WINDOW_API mv_result mv_print_job_create(const mv_print_job_desc *desc, mv_print_job **out_job);
/* Copies `width` x `height` RGBA8 pixels (straight alpha over white,
 * `stride` bytes per row). Pages smaller than the paper are centered. */
MV_WINDOW_API mv_result mv_print_job_add_page(mv_print_job *job, const void *rgba, int32_t width, int32_t height,
                                              int32_t stride);
MV_WINDOW_API uint32_t mv_print_job_page_count(const mv_print_job *job);
/* Start printing (or writing the PDF) on a helper thread; `done` runs once
 * on the UI thread. The job is consumed: do not use it again. A job with
 * no pages reports MV_ERROR_INVALID_STATE. */
MV_WINDOW_API mv_result mv_print_job_submit(mv_print_job *job, mv_print_done_fn done, void *userdata);
/* Discard a job that was not submitted. */
MV_WINDOW_API void mv_print_job_destroy(mv_print_job *job);

/* Write the pages of `job` to `path` as PDF now, synchronously (tests,
 * export). The job stays usable. */
MV_WINDOW_API mv_result mv_print_job_write_pdf(const mv_print_job *job, const char *path_utf8);

/* The platform's print dialog (PrintDlgExW; the portal's PreparePrint).
 * MV_ERROR_UNSUPPORTED (as the callback's status) where there is none:
 * Framework mode then uses its own print preview window. */
MV_WINDOW_API mv_result mv_print_dialog_show(const mv_print_dialog_desc *desc, mv_print_dialog_fn callback,
                                             void *userdata);

MV_EXTERN_C_END

#endif /* MIYOV_PRINT_H */
