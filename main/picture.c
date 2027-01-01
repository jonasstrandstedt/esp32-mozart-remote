#include "picture.h"

#include <stdlib.h>

// The JPEG reader that comes with LVGL, built in here under names of its own: the chip's ROM has another
// version with the same names, which the linker prefers and which has a different JDEC.
#include "src/lv_conf_internal.h"
#undef LV_USE_TJPGD
#define LV_USE_TJPGD 1
#define jd_prepare picture_jd_prepare
#define jd_decomp picture_jd_decomp
#define jd_mcu_load picture_jd_mcu_load
#define jd_mcu_output picture_jd_mcu_output
#define jd_restart picture_jd_restart
#include "src/libs/tjpgd/tjpgd.c"

#define WORK_SIZE 4096 // for the JPEG reader
#define SHRINK_MAX 16  // more would overflow the sums

typedef struct {
    picture_read_t read;
    void *from;
    uint16_t *out;
    int w, h;       // the result
    int rows;       // sums are kept for so many rows at a time, as the picture comes in strips
    int done;       // rows finished
    struct sum { uint16_t r, g, b, n; } *sums;
} job_t;

static size_t on_read(JDEC *jd, uint8_t *buf, size_t len)
{
    job_t *job = jd->device;
    return job->read(job->from, buf, len);
}

static void finish_rows(job_t *job, int end)
{
    for (; job->done < end; job->done++) {
        struct sum *sum = job->sums + job->done % job->rows * job->w;
        uint16_t *out = job->out + job->done * job->w;
        for (int x = 0; x < job->w; x++) {
            int n = sum[x].n ? sum[x].n : 1;
            out[x] = (sum[x].r / n >> 3) << 11 | (sum[x].g / n >> 2) << 5 | sum[x].b / n >> 3;
            sum[x] = (struct sum){0};
        }
    }
}

static int on_block(JDEC *jd, void *pixels, JRECT *rect)
{
    job_t *job = jd->device;
    const uint8_t *p = pixels; // blue, green, red
    finish_rows(job, rect->top * job->h / jd->height);
    for (int y = rect->top; y <= rect->bottom; y++) {
        struct sum *row = job->sums + y * job->h / jd->height % job->rows * job->w;
        for (int x = rect->left; x <= rect->right; x++, p += 3) {
            struct sum *sum = &row[x * job->w / jd->width];
            sum->b += p[0];
            sum->g += p[1];
            sum->r += p[2];
            sum->n++;
        }
    }
    return 1;
}

bool picture_decode(picture_read_t read, void *from, uint16_t *out, int max, int *w, int *h)
{
    JDEC jd;
    job_t job = {.read = read, .from = from, .out = out};
    void *work = malloc(WORK_SIZE);
    bool ok = work && jd_prepare(&jd, on_read, work, WORK_SIZE, &job) == JDR_OK && jd.width && jd.height;
    if (ok) {
        int longest = jd.width > jd.height ? jd.width : jd.height;
        int size = longest < max ? longest : max;
        job.w = jd.width * size / longest;
        job.h = jd.height * size / longest;
        job.rows = 16 * size / longest + 2; // a strip is at most 16 high
        ok = longest <= SHRINK_MAX * max && job.w && job.h;
    }
    if (ok) job.sums = calloc(job.rows * job.w, sizeof *job.sums);
    ok = ok && job.sums && jd_decomp(&jd, on_block, 0) == JDR_OK;
    if (ok) finish_rows(&job, job.h);
    free(job.sums);
    free(work);
    *w = job.w;
    *h = job.h;
    return ok;
}
