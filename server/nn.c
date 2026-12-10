/*
 * Forward pass of the policy-value network, in plain C (no libraries).
 * Must match OthelloNet in train/model.py exactly; tests/test_main.c checks it
 * against outputs saved by PyTorch.
 */

#include "server/nn.h"

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SQ     64                 /* squares on the board */
#define PLANES 4                  /* input: mine, opponent's, legal moves, ones */

struct nn {
    int          ch, blocks;
    float       *data;            /* every weight; the pointers below point into it */
    const float *inp_w, *inp_b;   /* 3x3 conv: [ch][4][3][3], [ch] */
    struct {
        const float *w1, *b1, *w2, *b2;   /* two 3x3 convs: [ch][ch][3][3], [ch] */
    } blk[NN_MAX_BLOCKS];
    const float *pc_w, *pc_b;     /* policy 1x1 conv: [2][ch], [2] */
    const float *pf_w, *pf_b;     /* policy fc: [64][128], [64] */
    const float *vc_w, *vc_b;     /* value 1x1 conv: [1][ch], [1] */
    const float *v1_w, *v1_b;     /* value fc1: [64][64], [64] */
    const float *v2_w, *v2_b;     /* value fc2: [1][64], [1] */
};

static long expected_floats(long ch, long blocks)
{
    return ch * PLANES * 9 + ch                     /* input conv */
         + blocks * 2 * (ch * ch * 9 + ch)          /* residual blocks */
         + 2 * ch + 2 + 64 * 128 + 64               /* policy head */
         + ch + 1 + 64 * 64 + 64 + 64 + 1;          /* value head */
}

static const float *take(const float **p, long n)
{
    const float *r = *p;
    *p += n;
    return r;
}

/* the file is little-endian, like every machine this runs on (x86, ARM) */
nn_t *nn_load(const char *path, char *err, size_t errlen)
{
    FILE   *f = fopen(path, "rb");
    char    magic[4];
    int32_t hdr[4];               /* version, channels, blocks, number of floats */
    nn_t   *net = NULL;
    long    count;

    if (f == NULL) {
        snprintf(err, errlen, "cannot open %s", path);
        return NULL;
    }
    if (fread(magic, 1, 4, f) != 4 || memcmp(magic, "OTHN", 4) != 0 ||
        fread(hdr, sizeof hdr[0], 4, f) != 4) {
        snprintf(err, errlen, "%s is not a network weights file", path);
        goto fail;
    }
    if (hdr[0] != 1) {
        snprintf(err, errlen, "%s: unsupported version %d", path, (int)hdr[0]);
        goto fail;
    }
    if (hdr[1] < 1 || hdr[1] > NN_MAX_CHANNELS || hdr[2] < 0 || hdr[2] > NN_MAX_BLOCKS) {
        snprintf(err, errlen, "%s: unsupported shape (%d channels, %d blocks)",
                 path, (int)hdr[1], (int)hdr[2]);
        goto fail;
    }
    count = expected_floats(hdr[1], hdr[2]);
    if (hdr[3] != count) {
        snprintf(err, errlen, "%s: header says %d floats, shape needs %ld", path, (int)hdr[3], count);
        goto fail;
    }

    net = calloc(1, sizeof *net);
    if (net == NULL || (net->data = malloc(count * sizeof(float))) == NULL) {
        snprintf(err, errlen, "out of memory");
        goto fail;
    }
    if (fread(net->data, sizeof(float), count, f) != (size_t)count || fgetc(f) != EOF) {
        snprintf(err, errlen, "%s: wrong file size", path);
        goto fail;
    }
    fclose(f);

    long ch = hdr[1];
    const float *p = net->data;
    net->ch = (int)ch;
    net->blocks = hdr[2];
    net->inp_w = take(&p, ch * PLANES * 9);
    net->inp_b = take(&p, ch);
    for (int k = 0; k < net->blocks; k++) {
        net->blk[k].w1 = take(&p, ch * ch * 9);
        net->blk[k].b1 = take(&p, ch);
        net->blk[k].w2 = take(&p, ch * ch * 9);
        net->blk[k].b2 = take(&p, ch);
    }
    net->pc_w = take(&p, 2 * ch);
    net->pc_b = take(&p, 2);
    net->pf_w = take(&p, 64 * 128);
    net->pf_b = take(&p, 64);
    net->vc_w = take(&p, ch);
    net->vc_b = take(&p, 1);
    net->v1_w = take(&p, 64 * 64);
    net->v1_b = take(&p, 64);
    net->v2_w = take(&p, 64);
    net->v2_b = take(&p, 1);
    return net;

fail:
    nn_free(net);
    fclose(f);
    return NULL;
}

void nn_free(nn_t *net)
{
    if (net == NULL)
        return;
    free(net->data);
    free(net);
}

/* ---------------------------------------------------------------- layers */

#define PAD 10                    /* board plus a ring of zeros: 10 x 10 */

/*
 * 3x3 convolution with zero padding (PyTorch Conv2d, padding=1): w[co][ci][3][3].
 * The input is first copied into `pad` (cin planes of 10 x 10, zero border) so the
 * inner loops have fixed lengths and no bounds checks, which lets the compiler
 * vectorize them.
 */
static void conv3x3(const float *in, int cin, float *out, int cout,
                    const float *w, const float *bias, float *pad)
{
    memset(pad, 0, (size_t)cin * PAD * PAD * sizeof(float));
    for (int ci = 0; ci < cin; ci++)
        for (int r = 0; r < 8; r++)
            memcpy(pad + ci * PAD * PAD + (r + 1) * PAD + 1, in + ci * SQ + r * 8, 8 * sizeof(float));

    for (int co = 0; co < cout; co++) {
        float *restrict o = out + co * SQ;   /* restrict: never overlaps pad, so no alias checks */

        for (int s = 0; s < SQ; s++)
            o[s] = bias[co];
        for (int ci = 0; ci < cin; ci++) {
            const float *k = w + ((long)co * cin + ci) * 9;

            for (int kr = 0; kr < 3; kr++) {
                for (int kc = 0; kc < 3; kc++) {
                    /* output (r, c) reads input (r + kr - 1, c + kc - 1) = pad (r + kr, c + kc) */
                    const float *restrict src = pad + ci * PAD * PAD + kr * PAD + kc;
                    float        wv = k[kr * 3 + kc];

                    for (int r = 0; r < 8; r++)
                        for (int c = 0; c < 8; c++)
                            o[r * 8 + c] += wv * src[r * PAD + c];
                }
            }
        }
    }
}

/* 1x1 convolution: w[co][ci] */
static void conv1x1(const float *in, int cin, float *out, int cout,
                    const float *w, const float *bias)
{
    for (int co = 0; co < cout; co++) {
        float *o = out + co * SQ;

        for (int s = 0; s < SQ; s++)
            o[s] = bias[co];
        for (int ci = 0; ci < cin; ci++) {
            float        wv = w[co * cin + ci];
            const float *x = in + ci * SQ;

            for (int s = 0; s < SQ; s++)
                o[s] += wv * x[s];
        }
    }
}

/* fully connected (PyTorch Linear): w[out][in] */
static void linear(const float *in, int nin, float *out, int nout,
                   const float *w, const float *bias)
{
    for (int o = 0; o < nout; o++) {
        float        sum = bias[o];
        const float *row = w + (long)o * nin;

        for (int i = 0; i < nin; i++)
            sum += row[i] * in[i];
        out[o] = sum;
    }
}

static void relu(float *x, int n)
{
    for (int i = 0; i < n; i++)
        if (x[i] < 0.0f)
            x[i] = 0.0f;
}

/* ---------------------------------------------------------------- forward */

void nn_eval(const nn_t *net, const board_t *b, int color, float logits[64], float *value)
{
    float x[PLANES * SQ];
    float h[NN_MAX_CHANNELS * SQ], t[NN_MAX_CHANNELS * SQ], u[NN_MAX_CHANNELS * SQ];
    float pad[NN_MAX_CHANNELS * PAD * PAD];
    float p[2 * SQ], v[SQ], v1[64], v2;
    int   ch = net->ch, opp = color_opponent(color);

    /* same planes as encode() in train/othello_env.py */
    for (int r = 0; r < BOARD_N; r++) {
        for (int c = 0; c < BOARD_N; c++) {
            int s = r * BOARD_N + c, cell = b->cell[r][c];

            x[s]          = cell == color ? 1.0f : 0.0f;
            x[SQ + s]     = cell == opp ? 1.0f : 0.0f;
            x[2 * SQ + s] = board_flips(b, color, r, c) > 0 ? 1.0f : 0.0f;
            x[3 * SQ + s] = 1.0f;
        }
    }

    conv3x3(x, PLANES, h, ch, net->inp_w, net->inp_b, pad);
    relu(h, ch * SQ);
    for (int k = 0; k < net->blocks; k++) {           /* h = relu(h + conv2(relu(conv1(h)))) */
        conv3x3(h, ch, t, ch, net->blk[k].w1, net->blk[k].b1, pad);
        relu(t, ch * SQ);
        conv3x3(t, ch, u, ch, net->blk[k].w2, net->blk[k].b2, pad);
        for (int i = 0; i < ch * SQ; i++) {
            float y = h[i] + u[i];
            h[i] = y > 0.0f ? y : 0.0f;
        }
    }

    /* policy head; flattened index = channel * 64 + square, as in PyTorch */
    conv1x1(h, ch, p, 2, net->pc_w, net->pc_b);
    relu(p, 2 * SQ);
    linear(p, 2 * SQ, logits, 64, net->pf_w, net->pf_b);

    /* value head */
    conv1x1(h, ch, v, 1, net->vc_w, net->vc_b);
    relu(v, SQ);
    linear(v, SQ, v1, 64, net->v1_w, net->v1_b);
    relu(v1, 64);
    linear(v1, 64, &v2, 1, net->v2_w, net->v2_b);
    *value = tanhf(v2);
}
