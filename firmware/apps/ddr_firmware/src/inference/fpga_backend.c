#include "backend.h"
#include "ai_tile_io.h"
#include "lenet_weights.h"
#include <string.h>
#if defined(__MICROBLAZE__)
#include "xparameters.h"
#endif
#if defined(XPAR_AI_TILE_0_BASEADDR) || defined(AI_TILE_EMULATE)
#define FPGA_COMPILED 1
#else
#define FPGA_COMPILED 0
#endif

/* Single physical engine, single owner. No CPU multiply fallback. Programmed
 * I/O scratch means hardware never accesses HTTP/job/DDR buffers asynchronously. */
typedef enum { INPUT, LOAD_B, LOAD_A, START_TILE, WAIT_TILE, READ_C, POOL } phase_t;
static struct {
    ai_job_t *owner;
    int8_t act[2][4096];
    unsigned src, layer, base_m, base_n, tm, tn, k, cursor, words;
    unsigned kernel_offset[256], row_offset[8], io_row, io_k;
    phase_t phase;
} context;
#ifdef AI_TILE_EMULATE
/* Host-only layer tracing for comparison with the imported golden fixtures. */
extern void ai_tile_trace(unsigned stage, const int8_t *data, unsigned count);
#define TRACE(stage, data, count) ai_tile_trace(stage, data, count)
#else
#define TRACE(stage, data, count) ((void)0)
#endif

static int supports(const ai_model_t *m)
{
    return m && !strcmp(m->id, "mnist") && ai_tile_present();
}
static int ready(void) { return context.owner == NULL; }
static void kernel_offsets(void)
{
    const lenet_layer_t *l = &lenet_layers[context.layer];
    unsigned k = 0;
    if (!l->kernel) {
        for (; k < l->in_c; ++k) context.kernel_offset[k] = k;
    } else {
        for (unsigned c = 0; c < l->in_c; ++c)
            for (unsigned y = 0; y < l->kernel; ++y)
                for (unsigned x = 0; x < l->kernel; ++x)
                    context.kernel_offset[k++] = (y * l->in_w + x) * l->in_c + c;
    }
}
static void tile_shape(void)
{
    const lenet_layer_t *l = &lenet_layers[context.layer];
    unsigned rows = l->out_h * l->out_w;
    context.tm = rows - context.base_m; if (context.tm > 8) context.tm = 8;
    context.tn = l->out_c - context.base_n; if (context.tn > 8) context.tn = 8;
    context.k = l->kernel ? l->in_c * l->kernel * l->kernel : l->in_c;
    context.words = (context.k + 3) / 4;
    context.cursor = 0;
    context.io_row = context.io_k = 0;
    for (unsigned r = 0; r < context.tm; ++r) {
        unsigned position = context.base_m + r;
        context.row_offset[r] = l->kernel ?
            ((position / l->out_w) * l->in_w + position % l->out_w) * l->in_c : 0;
    }
}
static ai_status_t start(ai_job_t *j)
{
    if (context.owner) return AI_BUSY; /* Runtime retains no borrowed buffer on rejection. */
    if (!ai_tile_present()) return AI_UNSUPPORTED;
    memset(&context, 0, sizeof context);
    context.owner = j;
    context.phase = INPUT;
    kernel_offsets();
    j->execution = "fpga-mac-cpu-epilogue-pio";
    /* The tile and MicroBlaze share clk_wiz_1/clk_out1 in this hardware ABI. */
#if defined(XPAR_MICROBLAZE_FREQ)
    j->accelerator_clock_hz = XPAR_MICROBLAZE_FREQ;
#elif defined(AI_TILE_EMULATE)
    j->accelerator_clock_hz = 100000000;
#endif
    ai_tile_write(0x0c, 4);
    return AI_BUSY;
}
static int8_t input_at(unsigned row, unsigned k)
{
    return context.act[context.src][context.row_offset[row] + context.kernel_offset[k]];
}
static int8_t quantize(int32_t value, unsigned relu)
{
    int64_t wide = value;
    int32_t q = wide >= 0 ? (int32_t)(wide / 128) : (int32_t)(-((-wide + 127) / 128));
    if (q > 127) q = 127;
    if (q < -128) q = -128;
    if (relu && q < 0) q = 0;
    return (int8_t)q;
}
static void next_layer(void)
{
    ++context.layer;
    context.base_m = context.base_n = 0;
    kernel_offsets();
    tile_shape(); context.phase = LOAD_B;
}
static ai_status_t step(ai_job_t *j)
{
    const lenet_layer_t *l = &lenet_layers[context.layer];
    if (context.owner != j) return AI_BUSY;
    if (context.phase == INPUT) {
        unsigned end = context.cursor + 64; if (end > 784) end = 784;
        const uint8_t *input = j->input.data;
        for (; context.cursor < end; ++context.cursor)
            context.act[0][context.cursor] = (int8_t)((127u * input[context.cursor] + 127u) / 255u);
        if (end == 784) { tile_shape(); context.phase = LOAD_B; }
    } else if (context.phase == LOAD_B || context.phase == LOAD_A) {
        unsigned rows = context.phase == LOAD_B ? context.tn : context.tm;
        unsigned limit = rows * context.words;
        for (unsigned budget = 0; budget < 16 && context.cursor < limit; ++budget, ++context.cursor) {
            unsigned row = context.io_row, k = context.io_k;
            uint32_t packed = 0;
            for (unsigned b = 0; b < 4 && k + b < context.k; ++b) {
                int8_t v = context.phase == LOAD_B ? l->weights[(context.base_n + row) * context.k + k + b] : input_at(row, k + b);
                packed |= (uint32_t)(uint8_t)v << (b * 8);
            }
            ai_tile_write((context.phase == LOAD_B ? 0x2000 : 0x1000) + row * 256 + k, packed);
            context.io_k += 4;
            if (context.io_k >= context.k) { context.io_k = 0; ++context.io_row; }
        }
        if (context.cursor == limit) {
            context.cursor = 0;
            context.io_row = context.io_k = 0;
            context.phase = context.phase == LOAD_B ? LOAD_A : START_TILE;
        }
    } else if (context.phase == START_TILE) {
        ai_tile_write(0x14, context.tm); ai_tile_write(0x18, context.tn); ai_tile_write(0x1c, context.k);
        ai_tile_write(0x0c, 1); context.phase = WAIT_TILE;
    } else if (context.phase == WAIT_TILE) {
        uint32_t status = ai_tile_read(0x10);
        if (status & 4) { ai_tile_write(0x0c, 4); context.owner = NULL; return AI_ERROR; }
        if (status & 2) {
            j->accelerator_cycles += ai_tile_read(0x20);
            j->accelerated_macs += context.tm * context.tn * context.k;
            context.cursor = 0; context.phase = READ_C;
        }
    } else if (context.phase == READ_C) {
        unsigned limit = context.tm * context.tn;
        for (unsigned budget = 0; budget < 16 && context.cursor < limit; ++budget, ++context.cursor) {
            unsigned row = context.cursor / context.tn, col = context.cursor % context.tn;
            uint32_t bits = ai_tile_read(0x3000 + (row * 8 + col) * 4);
            int32_t accumulator; memcpy(&accumulator, &bits, 4);
            accumulator += (int32_t)l->biases[context.base_n + col] * 128;
            context.act[1 - context.src][(context.base_m + row) * l->out_c + context.base_n + col] = quantize(accumulator, context.layer != 4);
        }
        if (context.cursor == limit) {
            context.base_m += context.tm;
            unsigned reload_b = 0;
            if (context.base_m == l->out_h * l->out_w) {
                context.base_m = 0; context.base_n += context.tn; reload_b = 1;
            }
            if (context.base_n == l->out_c) {
                TRACE(context.layer < 2 ? context.layer * 2 : context.layer + 3,
                    context.act[1 - context.src], l->out_h * l->out_w * l->out_c);
                if (context.layer < 2) { context.cursor = 0; context.phase = POOL; }
                else if (context.layer == 4) {
                    memcpy(j->storage.bytes, context.act[1 - context.src], 10); j->output.size = 10;
                    context.owner = NULL;
                    return j->accelerated_macs == 281640 ? AI_OK : AI_ERROR;
                } else { context.src = 1 - context.src; next_layer(); }
            } else { tile_shape(); context.phase = reload_b ? LOAD_B : LOAD_A; }
        }
    } else if (context.phase == POOL) {
        unsigned width = l->out_w / 2, count = width * (l->out_h / 2) * l->out_c;
        for (unsigned budget = 0; budget < 32 && context.cursor < count; ++budget, ++context.cursor) {
            unsigned c = context.cursor % l->out_c, pos = context.cursor / l->out_c;
            unsigned offset = ((pos / width) * 2 * l->out_w + (pos % width) * 2) * l->out_c + c;
            const int8_t *input = context.act[1 - context.src];
            int8_t max = input[offset];
            for (unsigned y = 0; y < 2; ++y) for (unsigned x = 0; x < 2; ++x) {
                int8_t v = input[offset + (y * l->out_w + x) * l->out_c]; if (v > max) max = v;
            }
            context.act[context.src][context.cursor] = max;
        }
        if (context.cursor == count) {
            TRACE(context.layer * 2 + 1, context.act[context.src], count);
            if (context.layer == 1) TRACE(4, context.act[context.src], count);
            next_layer();
        }
    }
    return AI_BUSY;
}
static void cancel(ai_job_t *j)
{
    if (context.owner != j) return;
    ai_tile_write(0x0c, 4); /* Synchronous PIO abort; no DMA/late writes exist. */
    context.owner = NULL;
}
const ai_backend_t ai_fpga_backend = { "fpga", FPGA_COMPILED, 1, AI_MAX_RANK,
    1u << AI_DTYPE_UINT8, AI_MAX_INPUT_BYTES, AI_MAX_OUTPUT_BYTES, supports, start, step, cancel, ready };
