/* Module: LeNet adapter for the generic GEMM tile. Software handles layer order and epilogues;
 * every model MAC is computed by FPGA. */
#include "backend.h"
/* Software adapter from LeNet to the generic GEMM engine. Layer order and tensor addressing
 * live here; the RTL computes only A x B. Each step performs bounded work and returns to the
 * main loop so MicroBlaze can continue servicing lwIP and HTTP. */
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
    /* Read from src and write to 1-src. Preserve NHWC order for dense-layer flattening. */
    int8_t act[2][4096];
    /* M is the output spatial position, N the output channel, and K the full dot-product
     * length. base_m/base_n select the tile origin; tm/tn are active rows/columns. cursor
     * tracks bounded copying and result reads across calls. */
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

/* Accept only the validated model when the matching hardware ABI is present. */
static int supports(const ai_model_t *m)
{
    return m && !strcmp(m->id, "mnist") && ai_tile_present();
}

/* Serialize access to the one physical MAC engine before borrowing an HTTP buffer. */
static int ready(void)
{
    return context.owner == NULL;
}

/* Precompute OIHW reduction offsets into NHWC input storage. */
static void kernel_offsets(void)
{
    /* Convolution weights use OIHW layout: K iterates input channel, kernel row, then kernel
     * column. Precompute offsets to avoid integer division for every operand byte. */
    const lenet_layer_t *l = &lenet_layers[context.layer];
    unsigned k = 0;
    if (!l->kernel) {
        for (; k < l->in_c; ++k)
            context.kernel_offset[k] = k;
    } else {
        for (unsigned c = 0; c < l->in_c; ++c)
            for (unsigned y = 0; y < l->kernel; ++y)
                for (unsigned x = 0; x < l->kernel; ++x)
                    context.kernel_offset[k++] = (y * l->in_w + x) * l->in_c + c;
    }
}

/* Select active tail dimensions and spatial offsets for the next bounded GEMM tile. */
static void tile_shape(void)
{
    /* Tail tiles may contain fewer than eight rows or columns. Do not pad the logical tensor. */
    const lenet_layer_t *l = &lenet_layers[context.layer];
    unsigned rows = l->out_h * l->out_w;
    context.tm = rows - context.base_m;
    if (context.tm > 8)
        context.tm = 8;
    context.tn = l->out_c - context.base_n;
    if (context.tn > 8)
        context.tn = 8;
    context.k = l->kernel ? l->in_c * l->kernel * l->kernel : l->in_c;
    context.words = (context.k + 3) / 4;
    context.cursor = 0;
    context.io_row = context.io_k = 0;
    for (unsigned r = 0; r < context.tm; ++r) {
        unsigned position = context.base_m + r;
        context.row_offset[r] =
            l->kernel ? ((position / l->out_w) * l->in_w + position % l->out_w) * l->in_c : 0;
    }
}

/* Claim the engine, initialize activation state and record the shared clock frequency. */
static ai_status_t start(ai_job_t *j)
{
    if (context.owner)
        return AI_BUSY; /* Runtime retains no borrowed buffer on rejection. */
    if (!ai_tile_present())
        return AI_UNSUPPORTED;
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
    ai_tile_write(AI_TILE_CONTROL, AI_TILE_ABORT);
    return AI_BUSY;
}

/* Read an activation through precomputed spatial and reduction offsets. */
static int8_t input_at(unsigned row, unsigned k)
{
    return context.act[context.src][context.row_offset[row] + context.kernel_offset[k]];
}

/* Apply portable floor ASR7, INT8 saturation and optional hidden-layer ReLU. */
static int8_t quantize(int32_t value, unsigned relu)
{
    /* Match the source ASR7 rule: round negative values toward negative infinity, not zero.
     * For example, -129 / 128 becomes -2. Bias has already been converted to accumulator
     * scale. Saturate once, after the full K reduction. */
    int64_t wide = value;
    int32_t q = wide >= 0 ? (int32_t)(wide / 128) : (int32_t)(-((-wide + 127) / 128));
    if (q > 127)
        q = 127;
    if (q < -128)
        q = -128;
    if (relu && q < 0)
        q = 0;
    return (int8_t)q;
}

/* Advance the static graph and prepare the first tile of the next layer. */
static void next_layer(void)
{
    ++context.layer;
    context.base_m = context.base_n = 0;
    kernel_offsets();
    tile_shape();
    context.phase = LOAD_B;
}

/* Advance one bounded state-machine slice, returning AI_BUSY until all layers complete. */
static ai_status_t step(ai_job_t *j)
{
    const lenet_layer_t *l = &lenet_layers[context.layer];
    if (context.owner != j)
        return AI_BUSY;
    if (context.phase == INPUT) {
        /* HTTP carries raw uint8 pixels. Do not crop or center authentic presets. This
         * conversion matches the source round(float32(pixel/255)*127) for every uint8 value. */
        unsigned end = context.cursor + 64;
        if (end > 784)
            end = 784;
        const uint8_t *input = j->input.data;
        for (; context.cursor < end; ++context.cursor)
            context.act[0][context.cursor] = (int8_t)((127u * input[context.cursor] + 127u) / 255u);
        if (end == 784) {
            tile_shape();
            context.phase = LOAD_B;
        }
    } else if (context.phase == LOAD_B || context.phase == LOAD_A) {
        /* B banks hold weights by output channel; A banks hold activations by spatial
         * position. Pack four INT8 bytes into one little-endian word. Return to network
         * processing after at most 16 words. */
        unsigned rows = context.phase == LOAD_B ? context.tn : context.tm;
        unsigned limit = rows * context.words;
        for (unsigned budget = 0; budget < 16 && context.cursor < limit;
             ++budget, ++context.cursor) {
            unsigned row = context.io_row, k = context.io_k;
            uint32_t packed = 0;
            for (unsigned b = 0; b < 4 && k + b < context.k; ++b) {
                int8_t v = context.phase == LOAD_B
                               ? l->weights[(context.base_n + row) * context.k + k + b]
                               : input_at(row, k + b);
                packed |= (uint32_t)(uint8_t)v << (b * 8);
            }
            ai_tile_write((context.phase == LOAD_B ? AI_TILE_B : AI_TILE_A) +
                              row * AI_TILE_BANK_BYTES + k,
                          packed);
            context.io_k += 4;
            if (context.io_k >= context.k) {
                context.io_k = 0;
                ++context.io_row;
            }
        }
        if (context.cursor == limit) {
            context.cursor = 0;
            context.io_row = context.io_k = 0;
            context.phase = context.phase == LOAD_B ? LOAD_A : START_TILE;
        }
    } else if (context.phase == START_TILE) {
        /* Each command produces a new C = A x B tile. */
        ai_tile_write(AI_TILE_M, context.tm);
        ai_tile_write(AI_TILE_N, context.tn);
        ai_tile_write(AI_TILE_K, context.k);
        ai_tile_write(AI_TILE_CONTROL, AI_TILE_START);
        context.phase = WAIT_TILE;
    } else if (context.phase == WAIT_TILE) {
        /* Do not spin while busy. Poll again on the next main-loop iteration. */
        uint32_t status = ai_tile_read(AI_TILE_STATUS);
        if (status & AI_TILE_ERROR) {
            ai_tile_write(AI_TILE_CONTROL, AI_TILE_ABORT);
            context.owner = NULL;
            return AI_ERROR;
        }
        if (status & AI_TILE_DONE) {
            /* Read the hardware busy-cycle counter, not a software time estimate.
             * Fixed LeNet shapes always issue the same 116 tiles. Every tile
             * takes K+1 cycles regardless of pixel values, including zeros.
             * Their sum is 9,644 cycles; operand transfers and CPU epilogues
             * happen outside this counter and can have variable latency. */
            j->accelerator_cycles += ai_tile_read(AI_TILE_CYCLES);
            j->accelerated_macs += context.tm * context.tn * context.k;
            context.cursor = 0;
            context.phase = READ_C;
        }
    } else if (context.phase == READ_C) {
        /* The FPGA has completed every MAC. MicroBlaze applies bias, ASR7, saturation, and
         * hidden-layer ReLU. Keep the final dense output signed. */
        unsigned limit = context.tm * context.tn;
        for (unsigned budget = 0; budget < 16 && context.cursor < limit;
             ++budget, ++context.cursor) {
            unsigned row = context.cursor / context.tn, col = context.cursor % context.tn;
            uint32_t bits = ai_tile_read(AI_TILE_C + (row * 8 + col) * 4);
            int32_t accumulator;
            memcpy(&accumulator, &bits, 4);
            accumulator += (int32_t)l->biases[context.base_n + col] * 128;
            context.act[1 - context.src][(context.base_m + row) * l->out_c + context.base_n + col] =
                quantize(accumulator, context.layer != 4);
        }
        if (context.cursor == limit) {
            /* Visit every M tile first to reuse the loaded B weights. Then load the next N
             * group or advance to the next layer. */
            context.base_m += context.tm;
            unsigned reload_b = 0;
            if (context.base_m == l->out_h * l->out_w) {
                context.base_m = 0;
                context.base_n += context.tn;
                reload_b = 1;
            }
            if (context.base_n == l->out_c) {
                TRACE(context.layer < 2 ? context.layer * 2 : context.layer + 3,
                      context.act[1 - context.src], l->out_h * l->out_w * l->out_c);
                if (context.layer < 2) {
                    context.cursor = 0;
                    context.phase = POOL;
                } else if (context.layer == 4) {
                    memcpy(j->storage.bytes, context.act[1 - context.src], 10);
                    j->output.size = 10;
                    context.owner = NULL;
                    return j->accelerated_macs == 281640 ? AI_OK : AI_ERROR;
                } else {
                    context.src = 1 - context.src;
                    next_layer();
                }
            } else {
                tile_shape();
                context.phase = reload_b ? LOAD_B : LOAD_A;
            }
        }
    } else if (context.phase == POOL) {
        /* Apply channel-wise 2x2 max pooling on the CPU after the first two convolutions. The
         * second pool preserves NHWC order and directly forms the 256-element dense input. */
        unsigned width = l->out_w / 2, count = width * (l->out_h / 2) * l->out_c;
        for (unsigned budget = 0; budget < 32 && context.cursor < count;
             ++budget, ++context.cursor) {
            unsigned c = context.cursor % l->out_c, pos = context.cursor / l->out_c;
            unsigned offset = ((pos / width) * 2 * l->out_w + (pos % width) * 2) * l->out_c + c;
            const int8_t *input = context.act[1 - context.src];
            int8_t max = input[offset];
            for (unsigned y = 0; y < 2; ++y)
                for (unsigned x = 0; x < 2; ++x) {
                    int8_t v = input[offset + (y * l->out_w + x) * l->out_c];
                    if (v > max)
                        max = v;
                }
            context.act[context.src][context.cursor] = max;
        }
        if (context.cursor == count) {
            TRACE(context.layer * 2 + 1, context.act[context.src], count);
            if (context.layer == 1)
                TRACE(4, context.act[context.src], count);
            next_layer();
        }
    }
    return AI_BUSY;
}

/* Synchronously abort PIO computation before relinquishing engine ownership. */
static void cancel(ai_job_t *j)
{
    if (context.owner != j)
        return;
    ai_tile_write(AI_TILE_CONTROL,
                  AI_TILE_ABORT); /* Synchronous PIO abort; no DMA/late writes exist. */
    context.owner = NULL;
}

const ai_backend_t ai_fpga_backend = {"fpga",
                                      FPGA_COMPILED,
                                      1,
                                      AI_MAX_RANK,
                                      1u << AI_DTYPE_UINT8,
                                      AI_MAX_INPUT_BYTES,
                                      AI_MAX_OUTPUT_BYTES,
                                      supports,
                                      start,
                                      step,
                                      cancel,
                                      ready};
