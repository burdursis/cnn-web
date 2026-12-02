/* Complete hardware inference adapter for the reusable MAC/vector engines.
 * MicroBlaze performs byte movement, address generation and command scheduling
 * only. Input rescaling, all MACs, bias/ASR/saturation/ReLU, pooling and argmax
 * execute in RTL. There is no numerical CPU fallback for the MNIST model. */
#include "backend.h"
#include "ai_tile_io.h"
#include "lenet_weights.h"
#include <string.h>
#if defined(__MICROBLAZE__)
#include "xparameters.h"
#endif
/* A matched BSP must expose both engines. Host MMIO exists only in tests. */
#if (defined(XPAR_AI_TILE_0_BASEADDR) && defined(XPAR_AI_OPS_0_BASEADDR)) ||                       \
    defined(AI_TILE_EMULATE)
#define FPGA_COMPILED 1
#else
#define FPGA_COMPILED 0
#endif

/* State transitions return to the main loop between bounded transfers.
 * MAC_WAIT and OP_WAIT poll distinct peripherals without blocking Ethernet. */
typedef enum {
    INPUT_LOAD,
    LOAD_B,
    LOAD_A,
    MAC_START,
    MAC_WAIT,
    ACC_LOAD,
    BIAS_LOAD,
    OP_WAIT,
    OP_READ,
    POOL_LOAD,
    ARGMAX_LOAD
} phase_t;

/* One owner shares two activation buffers across the graph. src names the
 * current layer input; the other buffer receives affine outputs. Pooling
 * writes back to src, so its output can feed the next convolution directly. */
static struct {
    ai_job_t *owner;
    int8_t act[2][4096];
    unsigned src, layer, base_m, base_n, tm, tn, k, cursor, words;
    uint16_t kernel_offset[256], pool_offset[864];
    uint16_t accumulator_offset[64], output_offset[64];
    uint32_t bias_words[16];
    unsigned row_offset[8], io_row, io_k;
    unsigned op, op_count, pool_base, pool_batch;
    phase_t phase;
} context;
#ifdef AI_TILE_EMULATE
extern void ai_tile_trace(unsigned stage, const int8_t *data, unsigned count);
#define TRACE(stage, data, count) ai_tile_trace(stage, data, count)
#else
#define TRACE(stage, data, count) ((void)0)
#endif

/* Both hardware interfaces must be present; old MAC-only BSPs stay unavailable. */
static int supports(const ai_model_t *model)
{
    return model && !strcmp(model->id, "mnist") && ai_tile_present();
}

/* Admission serializes the pair of physical engines across runtime jobs. */
static int ready(void)
{
    return context.owner == NULL;
}

/* Precompute im2col addresses, without changing activation values. */
static void kernel_offsets(void)
{
    const lenet_layer_t *layer = &lenet_layers[context.layer];
    unsigned index = 0;
    if (!layer->kernel) {
        for (; index < layer->in_c; ++index)
            context.kernel_offset[index] = index;
    } else {
        for (unsigned c = 0; c < layer->in_c; ++c)
            for (unsigned y = 0; y < layer->kernel; ++y)
                for (unsigned x = 0; x < layer->kernel; ++x)
                    context.kernel_offset[index++] = (y * layer->in_w + x) * layer->in_c + c;
    }
    /* Pool windows depend only on layer geometry. Calculate their addresses
     * once, rather than dividing/modulo for every transferred output byte. */
    if (context.layer < 2) {
        index = 0;
        for (unsigned y = 0; y < layer->out_h; y += 2)
            for (unsigned x = 0; x < layer->out_w; x += 2)
                for (unsigned c = 0; c < layer->out_c; ++c)
                    context.pool_offset[index++] = (y * layer->out_w + x) * layer->out_c + c;
    }
}

/* M indexes output positions, N channels, K the complete reduction. */
static void tile_shape(void)
{
    const lenet_layer_t *layer = &lenet_layers[context.layer];
    unsigned rows = layer->out_h * layer->out_w;
    context.tm = rows - context.base_m;
    if (context.tm > 8)
        context.tm = 8;
    context.tn = layer->out_c - context.base_n;
    if (context.tn > 8)
        context.tn = 8;
    context.k = layer->kernel ? layer->in_c * layer->kernel * layer->kernel : layer->in_c;
    context.words = (context.k + 3) / 4;
    context.cursor = context.io_row = context.io_k = 0;
    for (unsigned row = 0; row < context.tm; ++row) {
        unsigned position = context.base_m + row;
        context.row_offset[row] =
            layer->kernel
                ? ((position / layer->out_w) * layer->in_w + position % layer->out_w) * layer->in_c
                : 0;
    }
    /* Tables describe byte placement only. All value transformations remain
     * in hardware. Nested row/column counters avoid software division in the
     * accumulator, bias and output transfer loops on MicroBlaze. */
    unsigned index = 0;
    memset(context.bias_words, 0, sizeof context.bias_words);
    for (unsigned row = 0; row < context.tm; ++row)
        for (unsigned col = 0; col < context.tn; ++col, ++index) {
            context.accumulator_offset[index] = (row * 8 + col) * 4;
            context.output_offset[index] =
                (context.base_m + row) * layer->out_c + context.base_n + col;
            context.bias_words[index / 4] |= (uint32_t)(uint8_t)layer->biases[context.base_n + col]
                                             << ((index % 4) * 8);
        }
}

/* The caller has already selected the next input buffer. Reset tile/address
 * state; a new layer must load its own immutable weights before its first MAC. */
static void next_layer(void)
{
    ++context.layer;
    context.base_m = context.base_n = 0;
    kernel_offsets();
    tile_shape();
    context.phase = LOAD_B;
}

/* PIO commands never access HTTP/DDR buffers asynchronously. Abort both units
 * before relinquishing the owner, including cancellation during vector work. */
static void abort_engines(void)
{
    ai_tile_write(AI_TILE_CONTROL, AI_TILE_ABORT);
    ai_ops_write(AI_OP_CONTROL, AI_TILE_ABORT);
}

/* A terminal error leaves neither engine touching state owned by the job. */
static ai_status_t fail(void)
{
    abort_engines();
    context.owner = NULL;
    return AI_ERROR;
}

/* Start with raw input bytes and a clean hardware state. The runtime has
 * initialized per-job counters; only completed commands contribute to them. */
static ai_status_t start(ai_job_t *job)
{
    if (context.owner)
        return AI_BUSY;
    if (!ai_tile_present())
        return AI_UNSUPPORTED;
    memset(&context, 0, sizeof context);
    context.owner = job;
    context.phase = INPUT_LOAD;
    kernel_offsets();
    job->execution = "fpga-all-operators-pio";
#if defined(XPAR_MICROBLAZE_FREQ)
    job->accelerator_clock_hz = XPAR_MICROBLAZE_FREQ;
#elif defined(AI_TILE_EMULATE)
    job->accelerator_clock_hz = 100000000;
#endif
    abort_engines();
    return AI_BUSY;
}

/* Launch a bounded generic operator. The imported fractional shift remains 7;
 * opcode/configuration are explicit, with no automatic rescaling or fallback. */
static void launch_operator(unsigned opcode, unsigned count, unsigned configuration)
{
    context.op = opcode;
    context.op_count = count;
    context.cursor = 0;
    ai_ops_write(AI_OP_OPCODE, opcode);
    ai_ops_write(AI_OP_COUNT, count);
    ai_ops_write(AI_OP_CONFIG, configuration);
    ai_ops_write(AI_OP_CONTROL, AI_TILE_START);
    context.phase = OP_WAIT;
}

/* Copy raw HTTP bytes unchanged. The vector engine performs uint8 -> Q1.7. */
static void step_input(const ai_job_t *job)
{
    const uint8_t *pixels = job->input.data;
    for (unsigned budget = 0; budget < 16 && context.cursor < 196; ++budget, ++context.cursor) {
        uint32_t packed = 0;
        for (unsigned b = 0; b < 4; ++b)
            packed |= (uint32_t)pixels[context.cursor * 4 + b] << (b * 8);
        ai_ops_write(AI_OP_INPUT + context.cursor * 4, packed);
    }
    if (context.cursor == 196)
        launch_operator(AI_OP_U8_Q17, 784, 0);
}

/* Pack operands only. Index arithmetic lowers OIHW weights and NHWC tensors
 * into the generic outer-product layout; it is not numerical convolution. */
static void step_operands(void)
{
    const lenet_layer_t *layer = &lenet_layers[context.layer];
    unsigned loading_weights = context.phase == LOAD_B;
    unsigned limit = (loading_weights ? context.tn : context.tm) * context.words;
    unsigned end = context.cursor + 16;
    if (end > limit)
        end = limit;
    unsigned bank = context.io_row, offset = context.io_k, k = context.k;
    /* Select the transfer type once per slice. Keep row pointers and counters
     * local so uncached global state is not reread for each packed byte. */
    if (loading_weights) {
        const int8_t *row = layer->weights + (context.base_n + bank) * k;
        for (; context.cursor < end; ++context.cursor) {
            uint32_t packed = 0;
            for (unsigned b = 0; b < 4 && offset + b < k; ++b)
                packed |= (uint32_t)(uint8_t)row[offset + b] << (b * 8);
            ai_tile_write(AI_TILE_B + bank * AI_TILE_BANK_BYTES + offset, packed);
            offset += 4;
            if (offset >= k) {
                offset = 0;
                ++bank;
                row += k;
            }
        }
    } else {
        const int8_t *input = context.act[context.src];
        const uint16_t *kernel = context.kernel_offset;
        for (; context.cursor < end; ++context.cursor) {
            const int8_t *row = input + context.row_offset[bank];
            uint32_t packed = 0;
            for (unsigned b = 0; b < 4 && offset + b < k; ++b)
                packed |= (uint32_t)(uint8_t)row[kernel[offset + b]] << (b * 8);
            ai_tile_write(AI_TILE_A + bank * AI_TILE_BANK_BYTES + offset, packed);
            offset += 4;
            if (offset >= k) {
                offset = 0;
                ++bank;
            }
        }
    }
    context.io_row = bank;
    context.io_k = offset;
    if (context.cursor == limit) {
        context.cursor = context.io_row = context.io_k = 0;
        context.phase = loading_weights ? LOAD_A : MAC_START;
    }
}

/* Transfer completed INT32 sums without adding bias or quantizing in C. */
static void step_accumulators(void)
{
    unsigned count = context.tm * context.tn;
    for (unsigned budget = 0; budget < 16 && context.cursor < count; ++budget, ++context.cursor) {
        uint32_t bits = ai_tile_read(AI_TILE_C + context.accumulator_offset[context.cursor]);
        ai_ops_write(AI_OP_INPUT + context.cursor * 4, bits);
    }
    if (context.cursor == count) {
        context.cursor = 0;
        context.phase = BIAS_LOAD;
    }
}

/* Replicate the matching immutable bias byte for each output. The engine
 * performs bias*128, full-precision addition, ASR7, saturation and optional ReLU. */
static void step_biases(void)
{
    unsigned count = context.tm * context.tn, words = (count + 3) / 4;
    for (unsigned budget = 0; budget < 16 && context.cursor < words; ++budget, ++context.cursor)
        ai_ops_write(AI_OP_BIAS + context.cursor * 4, context.bias_words[context.cursor]);
    if (context.cursor == words)
        launch_operator(AI_OP_AFFINE, count, 7u | (context.layer != 4 ? AI_OP_RELU : 0u));
}

/* NHWC pool output contains one byte per channel at each half-sized position. */
static unsigned pooled_count(void)
{
    const lenet_layer_t *layer = &lenet_layers[context.layer];
    return (layer->out_w / 2) * (layer->out_h / 2) * layer->out_c;
}

/* MAX4 accepts at most 256 output windows in its private word scratch. */
static void prepare_pool(void)
{
    context.pool_batch = pooled_count() - context.pool_base;
    if (context.pool_batch > 256)
        context.pool_batch = 256;
    context.cursor = 0;
    context.phase = POOL_LOAD;
}

/* Gather four spatial samples without comparing them. MAX4 in RTL performs
 * the signed maximum; NHWC channel positions are preserved by address mapping. */
static void step_pool(void)
{
    const lenet_layer_t *layer = &lenet_layers[context.layer];
    const int8_t *input = context.act[1 - context.src];
    for (unsigned budget = 0; budget < 16 && context.cursor < context.pool_batch;
         ++budget, ++context.cursor) {
        unsigned offset = context.pool_offset[context.pool_base + context.cursor];
        uint32_t packed = (uint8_t)input[offset];
        packed |= (uint32_t)(uint8_t)input[offset + layer->out_c] << 8;
        packed |= (uint32_t)(uint8_t)input[offset + layer->out_w * layer->out_c] << 16;
        packed |= (uint32_t)(uint8_t)input[offset + (layer->out_w + 1) * layer->out_c] << 24;
        ai_ops_write(AI_OP_INPUT + context.cursor * 4, packed);
    }
    if (context.cursor == context.pool_batch)
        launch_operator(AI_OP_MAX4, context.pool_batch, 0);
}

/* Reuse B across all spatial M tiles before advancing the channel group. */
static void complete_tile(void)
{
    const lenet_layer_t *layer = &lenet_layers[context.layer];
    context.base_m += context.tm;
    unsigned reload_weights = 0;
    if (context.base_m == layer->out_h * layer->out_w) {
        context.base_m = 0;
        context.base_n += context.tn;
        reload_weights = 1;
    }
    if (context.base_n != layer->out_c) {
        tile_shape();
        context.phase = reload_weights ? LOAD_B : LOAD_A;
        return;
    }
    TRACE(context.layer < 2 ? context.layer * 2 : context.layer + 3, context.act[1 - context.src],
          layer->out_h * layer->out_w * layer->out_c);
    if (context.layer < 2) {
        context.pool_base = 0;
        prepare_pool();
    } else if (context.layer == 4) {
        context.cursor = 0;
        context.phase = ARGMAX_LOAD;
    } else {
        context.src = 1 - context.src;
        next_layer();
    }
}

/* Move vector-engine output bytes into the next activation tensor. No arithmetic
 * is applied to their values. Final dense output stays signed and unmodified. */
static void step_operator_output(void)
{
    unsigned words = (context.op_count + 3) / 4;
    for (unsigned budget = 0; budget < 16 && context.cursor < words; ++budget, ++context.cursor) {
        uint32_t packed = ai_ops_read(AI_OP_OUTPUT + context.cursor * 4);
        for (unsigned b = 0; b < 4 && context.cursor * 4 + b < context.op_count; ++b) {
            unsigned index = context.cursor * 4 + b;
            int8_t value = (int8_t)(uint8_t)(packed >> (b * 8));
            if (context.op == AI_OP_U8_Q17)
                context.act[0][index] = value;
            else if (context.op == AI_OP_MAX4)
                context.act[context.src][context.pool_base + index] = value;
            else
                context.act[1 - context.src][context.output_offset[index]] = value;
        }
    }
    if (context.cursor != words)
        return;
    if (context.op == AI_OP_U8_Q17) {
        tile_shape();
        context.phase = LOAD_B;
    } else if (context.op == AI_OP_AFFINE)
        complete_tile();
    else {
        context.pool_base += context.op_count;
        if (context.pool_base != pooled_count())
            prepare_pool();
        else {
            TRACE(context.layer * 2 + 1, context.act[context.src], context.pool_base);
            if (context.layer == 1)
                TRACE(4, context.act[context.src], context.pool_base);
            next_layer();
        }
    }
}

/* Copy ten signed logits verbatim; hardware owns comparison and tie breaking.
 * Unused bytes in the final word are ignored because the command count is ten. */
static void step_argmax_input(void)
{
    const int8_t *logits = context.act[1 - context.src];
    for (; context.cursor < 3; ++context.cursor) {
        uint32_t packed = 0;
        for (unsigned b = 0; b < 4 && context.cursor * 4 + b < 10; ++b)
            packed |= (uint32_t)(uint8_t)logits[context.cursor * 4 + b] << (b * 8);
        ai_ops_write(AI_OP_INPUT + context.cursor * 4, packed);
    }
    launch_operator(AI_OP_ARGMAX, 10, 0);
}

/* Every cycle count comes from a hardware completion register. Both numerical
 * engines are included; fixed graph dimensions still produce fixed core time. */
static ai_status_t poll_operator(ai_job_t *job)
{
    uint32_t status = ai_ops_read(AI_OP_STATUS);
    if (status & AI_TILE_ERROR)
        return fail();
    if (!(status & AI_TILE_DONE))
        return AI_BUSY;
    uint32_t cycles = ai_ops_read(AI_OP_CYCLES);
    job->operator_cycles += cycles;
    job->accelerator_cycles += cycles;
    context.cursor = 0;
    if (context.op != AI_OP_ARGMAX) {
        context.phase = OP_READ;
        return AI_BUSY;
    }
    uint32_t predicted = ai_ops_read(AI_OP_ARGMAX_INDEX);
    if (predicted >= 10 || job->accelerated_macs != 281640)
        return fail();
    job->predicted_class = predicted;
    job->has_classification = 1;
    memcpy(job->storage.bytes, context.act[1 - context.src], 10);
    job->output.size = 10;
    context.owner = NULL;
    return AI_OK;
}

/* Main-loop state dispatch: no spin loop, dot product, quantizer, pooling
 * comparison or classification decision executes on MicroBlaze. */
static ai_status_t step(ai_job_t *job)
{
    if (context.owner != job)
        return AI_BUSY;
    switch (context.phase) {
    case INPUT_LOAD:
        step_input(job);
        break;
    case LOAD_B:
    case LOAD_A:
        step_operands();
        break;
    case MAC_START:
        ai_tile_write(AI_TILE_M, context.tm);
        ai_tile_write(AI_TILE_N, context.tn);
        ai_tile_write(AI_TILE_K, context.k);
        ai_tile_write(AI_TILE_CONTROL, AI_TILE_START);
        context.phase = MAC_WAIT;
        break;
    case MAC_WAIT: {
        uint32_t status = ai_tile_read(AI_TILE_STATUS);
        if (status & AI_TILE_ERROR)
            return fail();
        if (status & AI_TILE_DONE) {
            uint32_t cycles = ai_tile_read(AI_TILE_CYCLES);
            job->mac_cycles += cycles;
            job->accelerator_cycles += cycles;
            job->accelerated_macs += context.tm * context.tn * context.k;
            context.cursor = 0;
            context.phase = ACC_LOAD;
        }
        break;
    }
    case ACC_LOAD:
        step_accumulators();
        break;
    case BIAS_LOAD:
        step_biases();
        break;
    case OP_WAIT:
        return poll_operator(job);
    case OP_READ:
        step_operator_output();
        break;
    case POOL_LOAD:
        step_pool();
        break;
    case ARGMAX_LOAD:
        step_argmax_input();
        break;
    }
    return AI_BUSY;
}

/* Disconnects and deadlines quiesce both PIO engines before buffer reuse. */
static void cancel(ai_job_t *job)
{
    if (context.owner != job)
        return;
    abort_engines();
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
