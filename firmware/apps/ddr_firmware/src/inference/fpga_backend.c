/* Generic MAC/local-tensor adapter. Intermediate tensors remain in the FPGA's
 * two 4 KiB activation slots. Weights and biases are uploaded once per model
 * cache lifetime; subsequent jobs upload pixels and address descriptors only.
 * Every numerical transformation and classification decision runs in RTL. */
#include "backend.h"
#include "ai_tile_io.h"
#include "lenet_weights.h"
#include <string.h>
#if defined(__MICROBLAZE__)
#include "xparameters.h"
#endif
#if (defined(XPAR_AI_TILE_0_BASEADDR) && defined(XPAR_AI_OPS_0_BASEADDR)) ||                       \
    defined(AI_TILE_EMULATE)
#define FPGA_COMPILED 1
#else
#define FPGA_COMPILED 0
#endif

typedef enum {
    MODEL_WEIGHTS,
    MODEL_BIASES,
    INPUT_LOAD,
    KERNEL_LOAD,
    LOAD_B,
    LOAD_B_WAIT,
    GATHER_START,
    OP_WAIT,
    MAC_START,
    MAC_WAIT,
    AFFINE_START,
    POOL_START,
    ARGMAX_START,
    OUTPUT_READ
} phase_t;

/* This model adapter owns graph scheduling, not numerical tensors. Hardware
 * row bases and gather offsets describe byte addresses independently of LeNet. */
static struct {
    ai_job_t *owner;
    unsigned src, layer, base_m, base_n, tm, tn, k, cursor, words;
    uint16_t kernel_offset[256], row_offset[8];
    unsigned io_row, io_k, op;
    unsigned weight_base[5], bias_base[5];
    phase_t phase;
} context;

/* Cache identity comes from the exported parameter digest. Both hardware tags
 * must match; reset, a partial upload or a model change causes a full reload.
 * This is an identity marker for trusted firmware, not a cryptographic check. */
static uint32_t model_tag(void)
{
    uint32_t tag = 0;
    for (unsigned i = 0; i < 8; ++i) {
        unsigned c = (unsigned char)lenet_parameters_sha256[i];
        tag = (tag << 4) | (c <= '9' ? c - '0' : c - 'a' + 10);
    }
    return tag ? tag : 1; /* Zero is reserved for an invalid/uninitialized cache. */
}
#ifdef AI_TILE_EMULATE
extern void ai_tensor_trace(unsigned stage, unsigned address, unsigned count);
#define TRACE(stage, address, count) ai_tensor_trace(stage, address, count)
#else
#define TRACE(stage, address, count) ((void)(count))
#endif

static int supports(const ai_model_t *model)
{
    return model && !strcmp(model->id, "mnist") && ai_tile_present();
}

/* Serialize both physical engines before borrowing HTTP input storage. */
static int ready(void)
{
    return context.owner == NULL;
}

/* Each descriptor preserves the imported ic/ky/kx reduction order. No input
 * values are read here; the local hardware gathers them from activation RAM. */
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
}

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
            context.src * AI_OP_SLOT_BYTES +
            (layer->kernel
                 ? ((position / layer->out_w) * layer->in_w + position % layer->out_w) * layer->in_c
                 : 0);
    }
}

/* Gather/bias tables change only at layer boundaries. B is subsequently reused
 * across spatial tiles, exactly as in the earlier PIO adapter. */
static void prepare_layer(void)
{
    context.base_m = context.base_n = 0;
    kernel_offsets();
    tile_shape();
    context.phase = KERNEL_LOAD;
}

static void abort_engines(void)
{
    ai_ops_write(AI_OP_CONTROL, AI_TILE_ABORT);
    ai_tile_write(AI_TILE_CONTROL, AI_TILE_ABORT);
}

static ai_status_t fail(void)
{
    abort_engines();
    context.owner = NULL;
    return AI_ERROR;
}

static ai_status_t start(ai_job_t *job)
{
    if (context.owner)
        return AI_BUSY;
    if (!ai_tile_present())
        return AI_UNSUPPORTED;
    memset(&context, 0, sizeof context);
    unsigned weights = 0, biases = 0;
    for (unsigned i = 0; i < 5; ++i) {
        const lenet_layer_t *layer = &lenet_layers[i];
        unsigned k = layer->kernel ? layer->in_c * layer->kernel * layer->kernel : layer->in_c;
        context.weight_base[i] = weights;
        context.bias_base[i] = biases;
        weights += layer->out_c * ((k + 3) / 4) * 4;
        biases += ((layer->out_c + 3) / 4) * 4;
    }
    if (weights > AI_TILE_MODEL_BYTES || biases > 256)
        return AI_UNSUPPORTED;
    context.owner = job;
    context.phase = INPUT_LOAD;
    job->execution = "fpga-local-tensors";
#if defined(XPAR_MICROBLAZE_FREQ)
    job->accelerator_clock_hz = XPAR_MICROBLAZE_FREQ;
#elif defined(AI_TILE_EMULATE)
    job->accelerator_clock_hz = 100000000;
#endif
    abort_engines();
    job->model_cache_hit = ai_tile_read(AI_TILE_MODEL_TAG) == model_tag() &&
                           ai_ops_read(AI_OP_MODEL_TAG) == model_tag();
    if (!job->model_cache_hit) {
        // Invalidate before the first byte; publish tags only after all layers.
        ai_tile_write(AI_TILE_MODEL_TAG, 0);
        ai_ops_write(AI_OP_MODEL_TAG, 0);
        tile_shape();
        context.phase = MODEL_WEIGHTS;
    }
    return AI_BUSY;
}

/* Every command has explicit arithmetic/configuration and a bounded descriptor.
 * Counts accumulate hardware busy registers, including internal RAM transfers. */
static void launch(unsigned opcode, unsigned count, unsigned configuration)
{
    context.op = opcode;
    context.cursor = 0;
    ai_ops_write(AI_OP_OPCODE, opcode);
    ai_ops_write(AI_OP_COUNT, count);
    ai_ops_write(AI_OP_CONFIG, configuration);
    ai_ops_write(AI_OP_CONTROL, AI_TILE_START);
    context.phase = OP_WAIT;
}

/* Raw input is the only uploaded activation tensor. The hardware converts it
 * in place using the exact imported uint8-to-Q1.7 rule. */
static void step_input(const ai_job_t *job)
{
    const uint8_t *pixels = job->input.data;
    for (unsigned budget = 0; budget < 16 && context.cursor < 196; ++budget, ++context.cursor) {
        uint32_t packed = 0;
        for (unsigned b = 0; b < 4; ++b)
            packed |= (uint32_t)pixels[context.cursor * 4 + b] << (b * 8);
        ai_ops_write(AI_OP_ACTIVATION + context.cursor * 4, packed);
    }
    if (context.cursor == 196) {
        ai_ops_write(AI_OP_SOURCE, 0);
        ai_ops_write(AI_OP_DESTINATION, 0);
        launch(AI_OP_U8_Q17, 784, 0);
    }
}

static void step_kernel(void)
{
    for (unsigned budget = 0; budget < 16 && context.cursor < context.k; ++budget, ++context.cursor)
        ai_ops_write(AI_OP_OFFSETS + context.cursor * 4, context.kernel_offset[context.cursor]);
    if (context.cursor == context.k) {
        context.cursor = 0;
        context.phase = LOAD_B;
    }
}

/* All layers' biases fit in the existing 256-byte RAM simultaneously. */
static void step_biases(ai_job_t *job)
{
    const lenet_layer_t *layer = &lenet_layers[context.layer];
    unsigned words = (layer->out_c + 3) / 4;
    for (unsigned budget = 0; budget < 16 && context.cursor < words; ++budget, ++context.cursor) {
        uint32_t packed = 0;
        for (unsigned b = 0; b < 4 && context.cursor * 4 + b < layer->out_c; ++b)
            packed |= (uint32_t)(uint8_t)layer->biases[context.cursor * 4 + b] << (b * 8);
        ai_ops_write(AI_OP_BIAS + context.bias_base[context.layer] + context.cursor * 4, packed);
        ++job->bias_upload_words;
    }
    if (context.cursor == words) {
        if (++context.layer < 5) {
            tile_shape();
            context.phase = MODEL_WEIGHTS;
        } else {
            ai_ops_write(AI_OP_MODEL_TAG, model_tag());
            ai_tile_write(AI_TILE_MODEL_TAG, model_tag());
            context.layer = context.cursor = 0;
            context.phase = INPUT_LOAD;
        }
    }
}

/* One cold upload, preserving OIHW/OI bytes and padding each output row to a
 * word boundary. Warm jobs never execute this loop or write B through PIO. */
static void step_weights(ai_job_t *job)
{
    const lenet_layer_t *layer = &lenet_layers[context.layer];
    unsigned limit = layer->out_c * context.words, end = context.cursor + 16;
    if (end > limit)
        end = limit;
    unsigned bank = context.io_row, offset = context.io_k, k = context.k;
    const int8_t *row = layer->weights + bank * k;
    for (; context.cursor < end; ++context.cursor) {
        uint32_t packed = 0;
        for (unsigned b = 0; b < 4 && offset + b < k; ++b)
            packed |= (uint32_t)(uint8_t)row[offset + b] << (b * 8);
        ai_tile_write(AI_TILE_MODEL + context.weight_base[context.layer] + context.cursor * 4,
                      packed);
        ++job->model_upload_words;
        offset += 4;
        if (offset >= k) {
            offset = 0;
            ++bank;
            row += k;
        }
    }
    context.io_row = bank;
    context.io_k = offset;
    if (context.cursor == limit) {
        context.cursor = 0;
        context.phase = MODEL_BIASES;
    }
}

/* Boot calls this through the runtime before opening the HTTP listener. Reuse
 * the same bounded loader and cache tags as recovery after a hardware reset;
 * no dummy image or numerical inference is needed to prepare the model. */
static ai_status_t prepare(ai_job_t *job)
{
    if (!context.owner) {
        ai_status_t status = start(job);
        if (status != AI_BUSY)
            return status;
    }
    if (context.owner != job)
        return AI_BUSY;
    if (context.phase == MODEL_WEIGHTS)
        step_weights(job);
    else if (context.phase == MODEL_BIASES)
        step_biases(job);
    if (context.phase == INPUT_LOAD) {
        context.owner = NULL;
        return AI_OK;
    }
    return AI_BUSY;
}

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
        context.phase = reload_weights ? LOAD_B : GATHER_START;
        return;
    }
    TRACE(context.layer < 2 ? context.layer * 2 : context.layer + 3,
          (1 - context.src) * AI_OP_SLOT_BYTES, layer->out_h * layer->out_w * layer->out_c);
    if (context.layer < 2)
        context.phase = POOL_START;
    else if (context.layer == 4)
        context.phase = ARGMAX_START;
    else {
        context.src = 1 - context.src;
        ++context.layer;
        prepare_layer();
    }
}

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
    if (context.op == AI_OP_U8_Q17)
        prepare_layer();
    else if (context.op == AI_OP_GATHER)
        context.phase = MAC_START;
    else if (context.op == AI_OP_AFFINE)
        complete_tile();
    else if (context.op == AI_OP_POOL) {
        const lenet_layer_t *layer = &lenet_layers[context.layer];
        unsigned count = (layer->out_w / 2) * (layer->out_h / 2) * layer->out_c;
        TRACE(context.layer * 2 + 1, context.src * AI_OP_SLOT_BYTES, count);
        if (context.layer == 1)
            TRACE(4, context.src * AI_OP_SLOT_BYTES, count);
        ++context.layer;
        prepare_layer();
    } else {
        uint32_t predicted = ai_ops_read(AI_OP_ARGMAX_INDEX);
        if (predicted >= 10 || job->accelerated_macs != 281640)
            return fail();
        job->predicted_class = predicted;
        job->has_classification = 1;
        context.cursor = 0;
        context.phase = OUTPUT_READ;
    }
    return AI_BUSY;
}

/* The main loop schedules generic commands. No intermediate activation, MAC
 * result or quantized tensor is copied into CPU/DDR storage. */
static ai_status_t step(ai_job_t *job)
{
    if (context.owner != job)
        return AI_BUSY;
    const lenet_layer_t *layer = &lenet_layers[context.layer];
    switch (context.phase) {
    case MODEL_WEIGHTS:
        step_weights(job);
        break;
    case MODEL_BIASES:
        step_biases(job);
        break;
    case INPUT_LOAD:
        step_input(job);
        break;
    case KERNEL_LOAD:
        step_kernel();
        break;
    case LOAD_B:
        ai_tile_write(AI_TILE_N, context.tn);
        ai_tile_write(AI_TILE_K, context.k);
        ai_tile_write(AI_TILE_MODEL_SOURCE,
                      context.weight_base[context.layer] + context.base_n * context.words * 4);
        ai_tile_write(AI_TILE_CONTROL, AI_TILE_LOAD_B);
        context.phase = LOAD_B_WAIT;
        break;
    case LOAD_B_WAIT: {
        uint32_t status = ai_tile_read(AI_TILE_STATUS);
        if (status & AI_TILE_ERROR)
            return fail();
        if (status & AI_TILE_DONE) {
            uint32_t cycles = ai_tile_read(AI_TILE_CYCLES);
            job->model_load_cycles += cycles;
            job->accelerator_cycles += cycles;
            context.phase = GATHER_START;
        }
        break;
    }
    case GATHER_START:
        ai_tile_write(AI_TILE_M, context.tm);
        ai_tile_write(AI_TILE_N, context.tn);
        ai_tile_write(AI_TILE_K, context.k);
        for (unsigned row = 0; row < context.tm; ++row)
            ai_ops_write(AI_OP_ROW_BASE + row * 4, context.row_offset[row]);
        launch(AI_OP_GATHER, context.tm * context.k, 0);
        break;
    case MAC_START:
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
            context.phase = AFFINE_START;
        }
        break;
    }
    case AFFINE_START:
        ai_ops_write(AI_OP_DESTINATION, (1 - context.src) * AI_OP_SLOT_BYTES +
                                            context.base_m * layer->out_c + context.base_n);
        ai_ops_write(AI_OP_STRIDE, layer->out_c);
        ai_ops_write(AI_OP_BIAS_BASE, context.bias_base[context.layer] + context.base_n);
        launch(AI_OP_AFFINE, context.tm * context.tn, 7u | (context.layer != 4 ? AI_OP_RELU : 0u));
        break;
    case POOL_START:
        ai_ops_write(AI_OP_SOURCE, (1 - context.src) * AI_OP_SLOT_BYTES);
        ai_ops_write(AI_OP_DESTINATION, context.src * AI_OP_SLOT_BYTES);
        ai_ops_write(AI_OP_STRIDE, layer->out_w * layer->out_c);
        ai_ops_write(AI_OP_CHANNELS, layer->out_c);
        ai_ops_write(AI_OP_WIDTH, layer->out_w / 2);
        launch(AI_OP_POOL, (layer->out_w / 2) * (layer->out_h / 2) * layer->out_c, 0);
        break;
    case ARGMAX_START:
        ai_ops_write(AI_OP_SOURCE, (1 - context.src) * AI_OP_SLOT_BYTES);
        launch(AI_OP_ARGMAX, 10, 0);
        break;
    case OP_WAIT:
        return poll_operator(job);
    case OUTPUT_READ:
        /* Only the ten final signed logits leave local activation memory. */
        for (unsigned word = 0; word < 3; ++word) {
            uint32_t packed =
                ai_ops_read(AI_OP_ACTIVATION + (1 - context.src) * AI_OP_SLOT_BYTES + word * 4);
            for (unsigned b = 0; b < 4 && word * 4 + b < 10; ++b)
                job->storage.bytes[word * 4 + b] = (uint8_t)(packed >> (b * 8));
        }
        job->output.size = 10;
        context.owner = NULL;
        return AI_OK;
    }
    return AI_BUSY;
}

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
                                      ready,
                                      prepare};
