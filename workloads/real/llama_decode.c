/* LLM token decode traced for the real-trace path (workloads/real/README.md).
 *
 * usage: llama_decode CHECKPOINT TOKENIZER STEPS SEED
 *
 * Decodes STEPS tokens, starting from BOS, with llama2.c by Andrej Karpathy
 * (MIT license). This file includes llama2.c's run.c, which real_trace.py
 * checks against its pinned SHA-256 and puts on the include path; run.c
 * supplies the model loading, tokenizer and sampler (temperature 1.0, top-p
 * 0.9, seeded with SEED). forward() is run.c's, restated with markers: the
 * accelerator runs every matrix multiply, including attention's QK^T and AV
 * per head, and the CPU everything else (embedding lookup, RMSnorm, RoPE,
 * softmax, SwiGLU, residual adds and sampling). The heads' attention loop is
 * split in three (all QK^T, all softmax, all AV), which computes the same
 * values with fewer phase changes. Token 0 is the warm-up; window "steady"
 * covers the rest.
 *
 * Before each matrix multiply a GEMM marker names its operands, so that
 * real_trace.py can check them against the accesses and, with --scalesim, run
 * SCALE-Sim for them. Markers are Valgrind client requests, as in
 * gemm_pipeline.c: compiler barriers that do nothing outside Valgrind.
 *
 * forward_marked() is derived from llama2.c's run.c, under its license:
 *
 * MIT License
 *
 * Copyright (c) 2023 Andrej
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in all
 * copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
 * SOFTWARE.
 */
#define TESTING /* leaves out run.c's main() */
#include "run.c"

#include <stdint.h>
#include <valgrind/valgrind.h>

#define CPU 0
#define ACCELERATOR 1

static int running_agent = -1;

static void phase(int agent) {
    if (agent != running_agent)
        VALGRIND_PRINTF("DGC PHASE %d\n", agent);
    running_agent = agent;
}

static void declare(const char *name, const float *address, size_t floats, const char *owner) {
    VALGRIND_PRINTF("DGC BUF %s %p %zu %s\n", name, (void *)address, floats * sizeof(float),
                    owner);
}

/* Marks C (m x n) = A (m x k) x B (k x n). Element [r][c] of each operand is
 * element offset + r * row_stride + c * col_stride of the named buffer. */
static void gemm(int m, int n, int k, const char *a, long a_offset, long a_row, long a_col,
                 const char *b, long b_offset, long b_row, long b_col, const char *c,
                 long c_offset, long c_row, long c_col) {
    VALGRIND_PRINTF("DGC GEMM %d %d %d %s %ld %ld %ld %s %ld %ld %ld %s %ld %ld %ld\n", m, n, k,
                    a, a_offset, a_row, a_col, b, b_offset, b_row, b_col, c, c_offset, c_row,
                    c_col);
}

/* run.c's matmul: out (d) = W (d x n, row-major) x in (n). As a GEMM it is
 * C (1 x d) = in (1 x n) x W^T, whose element [k][j] is W[j][k]: row stride 1,
 * column stride n. `out` and `w` are at element out_offset and w_offset of
 * their buffers; `in` starts its buffer. */
static void marked_matmul(float *out, const char *out_name, long out_offset, float *in,
                          const char *in_name, float *w, const char *w_name, long w_offset,
                          int n, int d) {
    gemm(1, d, n, in_name, 0, n, 1, w_name, w_offset, 1, n, out_name, out_offset, d, 1);
    matmul(out, in, w + w_offset, n, d);
}

static float *forward_marked(Transformer *transformer, int token, int pos) {
    Config *p = &transformer->config;
    TransformerWeights *w = &transformer->weights;
    RunState *s = &transformer->state;
    float *x = s->x;
    int dim = p->dim;
    int kv_dim = (p->dim * p->n_kv_heads) / p->n_heads;
    int kv_mul = p->n_heads / p->n_kv_heads;
    int hidden_dim = p->hidden_dim;
    int head_size = dim / p->n_heads;
    char key_cache[32], value_cache[32];

    phase(CPU);
    memcpy(x, w->token_embedding_table + token * dim, dim * sizeof(*x));

    for (int l = 0; l < p->n_layers; l++) {
        rmsnorm(s->xb, x, w->rms_att_weight + l * dim, dim);

        /* Each layer's KV cache is its own buffer, so a handoff covers one layer. */
        snprintf(key_cache, sizeof key_cache, "key_cache_%d", l);
        snprintf(value_cache, sizeof value_cache, "value_cache_%d", l);
        int loff = l * p->seq_len * kv_dim;
        s->k = s->key_cache + loff + pos * kv_dim;
        s->v = s->value_cache + loff + pos * kv_dim;

        phase(ACCELERATOR);
        marked_matmul(s->q, "q", 0, s->xb, "xb", w->wq, "wq", (long)l * dim * dim, dim, dim);
        marked_matmul(s->k, key_cache, (long)pos * kv_dim, s->xb, "xb", w->wk, "wk",
                      (long)l * dim * kv_dim, dim, kv_dim);
        marked_matmul(s->v, value_cache, (long)pos * kv_dim, s->xb, "xb", w->wv, "wv",
                      (long)l * dim * kv_dim, dim, kv_dim);

        phase(CPU);
        for (int i = 0; i < dim; i += 2) {
            int head_dim = i % head_size;
            float freq = 1.0f / powf(10000.0f, head_dim / (float)head_size);
            float val = pos * freq;
            float fcr = cosf(val);
            float fci = sinf(val);
            int rotn = i < kv_dim ? 2 : 1;
            for (int v = 0; v < rotn; v++) {
                float *vec = v == 0 ? s->q : s->k;
                float v0 = vec[i];
                float v1 = vec[i + 1];
                vec[i] = v0 * fcr - v1 * fci;
                vec[i + 1] = v0 * fci + v1 * fcr;
            }
        }

        /* Scores: att[h][t] = q_h . k_t / sqrt(head_size), a GEMM per head whose
         * B[i][t] is key_cache[t][kv head][i]. The scale is fused into it. */
        phase(ACCELERATOR);
        for (int h = 0; h < p->n_heads; h++) {
            int kv_offset = (h / kv_mul) * head_size;
            gemm(1, pos + 1, head_size, "q", (long)h * head_size, head_size, 1, key_cache,
                 kv_offset, 1, kv_dim, "att", (long)h * p->seq_len, p->seq_len, 1);
            float *q = s->q + h * head_size;
            float *att = s->att + h * p->seq_len;
            for (int t = 0; t <= pos; t++) {
                float *k = s->key_cache + loff + t * kv_dim + kv_offset;
                float score = 0.0f;
                for (int i = 0; i < head_size; i++)
                    score += q[i] * k[i];
                att[t] = score / sqrtf(head_size);
            }
        }

        phase(CPU);
        for (int h = 0; h < p->n_heads; h++)
            softmax(s->att + h * p->seq_len, pos + 1);

        /* xb_h = att_h x V, a GEMM per head whose B[t][i] is
         * value_cache[t][kv head][i]; then the output projection. */
        phase(ACCELERATOR);
        for (int h = 0; h < p->n_heads; h++) {
            int kv_offset = (h / kv_mul) * head_size;
            gemm(1, head_size, pos + 1, "att", (long)h * p->seq_len, p->seq_len, 1, value_cache,
                 kv_offset, kv_dim, 1, "xb", (long)h * head_size, head_size, 1);
            float *att = s->att + h * p->seq_len;
            float *xb = s->xb + h * head_size;
            memset(xb, 0, head_size * sizeof(float));
            for (int t = 0; t <= pos; t++) {
                float *v = s->value_cache + loff + t * kv_dim + kv_offset;
                float a = att[t];
                for (int i = 0; i < head_size; i++)
                    xb[i] += a * v[i];
            }
        }
        marked_matmul(s->xb2, "xb2", 0, s->xb, "xb", w->wo, "wo", (long)l * dim * dim, dim, dim);

        phase(CPU);
        for (int i = 0; i < dim; i++)
            x[i] += s->xb2[i];
        rmsnorm(s->xb, x, w->rms_ffn_weight + l * dim, dim);

        phase(ACCELERATOR);
        marked_matmul(s->hb, "hb", 0, s->xb, "xb", w->w1, "w1", (long)l * dim * hidden_dim, dim,
                      hidden_dim);
        marked_matmul(s->hb2, "hb2", 0, s->xb, "xb", w->w3, "w3", (long)l * dim * hidden_dim,
                      dim, hidden_dim);

        phase(CPU);
        for (int i = 0; i < hidden_dim; i++) {
            float val = s->hb[i];
            val *= (1.0f / (1.0f + expf(-val)));
            val *= s->hb2[i];
            s->hb[i] = val;
        }

        phase(ACCELERATOR);
        marked_matmul(s->xb, "xb", 0, s->hb, "hb", w->w2, "w2", (long)l * dim * hidden_dim,
                      hidden_dim, dim);

        phase(CPU);
        for (int i = 0; i < dim; i++)
            x[i] += s->xb[i];
    }

    rmsnorm(x, x, w->rms_final_weight, dim);

    phase(ACCELERATOR);
    marked_matmul(s->logits, "logits", 0, x, "x", w->wcls,
                  w->wcls == w->token_embedding_table ? "embedding" : "wcls", 0, p->dim,
                  p->vocab_size);
    phase(CPU);
    return s->logits;
}

int main(int argc, char **argv) {
    if (argc != 5) {
        fprintf(stderr, "usage: llama_decode CHECKPOINT TOKENIZER STEPS SEED\n");
        return 2;
    }
    int steps = atoi(argv[3]);
    unsigned long long seed = strtoull(argv[4], NULL, 10);
    if (steps < 1 || seed < 1) {
        fprintf(stderr, "llama_decode: need STEPS >= 1 and SEED >= 1\n");
        return 2;
    }
    Transformer t;
    read_checkpoint(argv[1], &t.config, &t.weights, &t.fd, &t.data, &t.file_size);
    Config *p = &t.config;
    if (steps > p->seq_len) {
        fprintf(stderr, "llama_decode: STEPS is above the model's seq_len %d\n", p->seq_len);
        return 2;
    }
    /* The KV cache and scores hold only the positions decoded. */
    p->seq_len = steps;
    malloc_run_state(&t.state, p);
    Tokenizer tokenizer;
    build_tokenizer(&tokenizer, argv[2], p->vocab_size);
    Sampler sampler;
    build_sampler(&sampler, p->vocab_size, 1.0f, 0.9f, seed);

    TransformerWeights *w = &t.weights;
    RunState *s = &t.state;
    int kv_dim = (p->dim * p->n_kv_heads) / p->n_heads;
    size_t layers = p->n_layers, dim = p->dim, hidden = p->hidden_dim;
    /* The embedding table is also the classifier (wcls) unless the checkpoint
     * has its own; the CPU reads it for the lookup, the accelerator for logits. */
    declare("embedding", w->token_embedding_table, p->vocab_size * dim, "shared");
    if (w->wcls != w->token_embedding_table)
        declare("wcls", w->wcls, p->vocab_size * dim, "1");
    declare("rms_att", w->rms_att_weight, layers * dim, "0");
    declare("rms_ffn", w->rms_ffn_weight, layers * dim, "0");
    declare("rms_final", w->rms_final_weight, dim, "0");
    declare("wq", w->wq, layers * dim * dim, "1");
    declare("wk", w->wk, layers * dim * kv_dim, "1");
    declare("wv", w->wv, layers * dim * kv_dim, "1");
    declare("wo", w->wo, layers * dim * dim, "1");
    declare("w1", w->w1, layers * dim * hidden, "1");
    declare("w2", w->w2, layers * hidden * dim, "1");
    declare("w3", w->w3, layers * dim * hidden, "1");
    declare("x", s->x, dim, "shared");
    declare("xb", s->xb, dim, "shared");
    declare("xb2", s->xb2, dim, "shared");
    declare("hb", s->hb, hidden, "shared");
    declare("hb2", s->hb2, hidden, "shared");
    declare("q", s->q, dim, "shared");
    declare("att", s->att, (size_t)p->n_heads * p->seq_len, "shared");
    declare("logits", s->logits, p->vocab_size, "shared");
    for (int l = 0; l < p->n_layers; l++) {
        size_t layer = (size_t)p->seq_len * kv_dim;
        char name[32];
        snprintf(name, sizeof name, "key_cache_%d", l);
        declare(name, s->key_cache + l * layer, layer, "shared");
        snprintf(name, sizeof name, "value_cache_%d", l);
        declare(name, s->value_cache + l * layer, layer, "shared");
    }
    /* Top-p sampling's sort buffer: (probability, index) pairs, 8 bytes each. */
    declare("probindex", (float *)sampler.probindex, p->vocab_size * 2, "0");

    int token = 1; /* BOS */
    for (int pos = 0; pos < steps; pos++) {
        if (pos == 1)
            VALGRIND_PRINTF("DGC WINDOW BEGIN steady\n");
        float *logits = forward_marked(&t, token, pos);
        int next = sample(&sampler, logits);
        safe_printf(decode(&tokenizer, token, next));
        token = next;
    }
    if (steps > 1)
        VALGRIND_PRINTF("DGC WINDOW END steady\n");
    VALGRIND_PRINTF("DGC END\n");
    printf("\n");
    free_sampler(&sampler);
    free_tokenizer(&tokenizer);
    free_transformer(&t);
    return 0;
}
