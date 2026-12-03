/* Test-only MMIO oracle for both FPGA engines, never linked into firmware.
 * The production scheduler moves the same bytes and commands used on board;
 * this file supplies independent mathematical results for host verification.
 * Host accuracy is reported separately from physical FPGA measurements. */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include "inference/inference.h"
#include "inference/model_registry.h"
#include "inference/ai_tile_io.h"
static uint32_t a[512], b[512], m, n, k, status, cycles;
static uint32_t model[AI_TILE_MODEL_BYTES / 4], model_source, weight_tag, bias_tag;
static unsigned weight_writes, bias_writes, load_commands;
static int32_t c[64];
static FILE *trace;
static unsigned trace_stage;
static unsigned hold_busy, fail_next;

int ai_tile_present(void)
{
    return 1;
}

static uint8_t activation[8192], bias_bytes[256];
static unsigned offsets[256], row_base[8], activation_reads, activation_writes;
static FILE *mmio;

static void record(unsigned kind, unsigned target, unsigned address, uint32_t value)
{
    if (mmio)
        fprintf(mmio, "%u %u %04x %08x\n", kind, target, address, value);
}

void ai_tensor_trace(unsigned stage, unsigned address, unsigned count)
{
    if (!trace)
        return;
    assert(stage == trace_stage++ && address + count <= sizeof activation);
    assert(fwrite(activation + address, 1, count, trace) == count);
    for (unsigned i = 0; i < count; ++i)
        record(2, 1, AI_OP_ACTIVATION + address + i, activation[address + i]);
}

static int byte_at(const uint32_t *words, unsigned bank, unsigned index)
{
    unsigned value = (words[bank * 64 + index / 4] >> (index % 4 * 8)) & 255;
    return value < 128 ? (int)value : (int)value - 256;
}

uint32_t ai_tile_read(uint32_t offset)
{
    if (offset == AI_TILE_MODEL_TAG) {
        record(1, 0, offset, weight_tag);
        return weight_tag;
    }
    if (offset == 0x10) {
        record(1, 0, offset, status);
        return status;
    }
    if (offset == 0x20) {
        record(1, 0, offset, cycles);
        return cycles;
    }
    /* Any CPU C read would reintroduce an intermediate transfer. Only the
     * local tensor oracle may access c directly, through its private port. */
    assert(0 && "CPU must not read MAC C in the local-tensor backend");
    return 0;
}

void ai_tile_write(uint32_t offset, uint32_t value)
{
    record(0, 0, offset, value);
    assert(offset < AI_TILE_A || offset >= AI_TILE_B + 2048); /* No CPU A or B uploads. */
    if (offset >= AI_TILE_MODEL && offset < AI_TILE_MODEL + AI_TILE_MODEL_BYTES) {
        model[(offset - AI_TILE_MODEL) / 4] = value;
        weight_tag = 0;
        ++weight_writes;
        return;
    }
    if (offset == AI_TILE_MODEL_TAG) {
        weight_tag = value;
        return;
    }
    if (offset == AI_TILE_MODEL_SOURCE) {
        assert(!(value & 3) && value < AI_TILE_MODEL_BYTES);
        model_source = value;
        return;
    }
    if (offset >= 0x1000 && offset < 0x1800) {
        a[(offset - 0x1000) / 4] = value;
        return;
    }
    if (offset >= 0x2000 && offset < 0x2800) {
        b[(offset - 0x2000) / 4] = value;
        return;
    }
    if (offset == 0x14) {
        m = value;
        return;
    }
    if (offset == 0x18) {
        n = value;
        return;
    }
    if (offset == 0x1c) {
        k = value;
        return;
    }
    assert(offset == 0x0c);
    if (value == 4 || value == 2) {
        status = 0;
        return;
    }
    if (value == AI_TILE_LOAD_B) {
        unsigned words = (k + 3) / 4;
        assert(weight_tag && n && n <= 8 && k && k <= 256);
        assert(model_source + n * words * 4 <= AI_TILE_MODEL_BYTES);
        if (fail_next == 2) {
            fail_next = 0;
            status = 4;
            return;
        }
        if (hold_busy == 2) {
            status = 1;
            return;
        }
        for (unsigned col = 0; col < n; ++col)
            memcpy(b + col * 64, model + model_source / 4 + col * words, words * 4);
        cycles = 2 * n * words;
        status = AI_TILE_DONE;
        ++load_commands;
        return;
    }
    assert(value == 1 && m && m <= 8 && n && n <= 8 && k && k <= 256);
    if (fail_next == 3) {
        fail_next = 0;
        status = 4;
        return;
    }
    if (hold_busy == 3) {
        status = 1;
        return;
    }
    memset(c, 0, sizeof c);
    for (unsigned row = 0; row < m; ++row)
        for (unsigned col = 0; col < n; ++col)
            for (unsigned p = 0; p < k; ++p)
                c[row * 8 + col] += byte_at(a, row, p) * byte_at(b, col, p);
    cycles = k + 1;
    status = 2;
}

/* Independent local-tensor model. Only tests execute these numerical loops. */
static unsigned op_code, op_count, op_configuration, op_status, op_cycles, op_best;
static unsigned source, destination, stride, bias_base, channels, width;

uint32_t ai_ops_read(uint32_t offset)
{
    uint32_t value;
    if (offset == AI_OP_MODEL_TAG)
        value = bias_tag;
    else if (offset == AI_OP_STATUS)
        value = op_status;
    else if (offset == AI_OP_CYCLES)
        value = op_cycles;
    else if (offset == AI_OP_ARGMAX_INDEX)
        value = op_best;
    else {
        assert(offset >= AI_OP_ACTIVATION && offset < AI_OP_ACTIVATION + 8192 && !(offset & 3));
        unsigned address = offset - AI_OP_ACTIVATION;
        value = 0;
        for (unsigned b = 0; b < 4; ++b)
            value |= (uint32_t)activation[address + b] << (b * 8);
        ++activation_reads;
    }
    record(1, 1, offset, value);
    return value;
}

static int signed_byte(uint8_t value)
{
    return value < 128 ? value : (int)value - 256;
}

void ai_ops_write(uint32_t offset, uint32_t value)
{
    record(0, 1, offset, value);
    if (offset == AI_OP_MODEL_TAG) {
        bias_tag = value;
        return;
    }
    if (offset >= AI_OP_ACTIVATION && offset < AI_OP_ACTIVATION + 8192) {
        unsigned address = offset - AI_OP_ACTIVATION;
        for (unsigned b = 0; b < 4; ++b)
            activation[address + b] = (uint8_t)(value >> (b * 8));
        ++activation_writes;
        return;
    }
    if (offset >= AI_OP_OFFSETS && offset < AI_OP_OFFSETS + 1024) {
        offsets[(offset - AI_OP_OFFSETS) / 4] = value;
        return;
    }
    if (offset >= AI_OP_ROW_BASE && offset < AI_OP_ROW_BASE + 32) {
        row_base[(offset - AI_OP_ROW_BASE) / 4] = value;
        return;
    }
    if (offset >= AI_OP_BIAS && offset < AI_OP_BIAS + 256) {
        bias_tag = 0;
        ++bias_writes;
        for (unsigned b = 0; b < 4; ++b)
            bias_bytes[offset - AI_OP_BIAS + b] = (uint8_t)(value >> (b * 8));
        return;
    }
    if (offset == AI_OP_OPCODE) {
        op_code = value;
        return;
    }
    if (offset == AI_OP_COUNT) {
        op_count = value;
        return;
    }
    if (offset == AI_OP_CONFIG) {
        op_configuration = value;
        return;
    }
    if (offset == AI_OP_SOURCE) {
        source = value;
        return;
    }
    if (offset == AI_OP_DESTINATION) {
        destination = value;
        return;
    }
    if (offset == AI_OP_STRIDE) {
        stride = value;
        return;
    }
    if (offset == AI_OP_BIAS_BASE) {
        bias_base = value;
        return;
    }
    if (offset == AI_OP_CHANNELS) {
        channels = value;
        return;
    }
    if (offset == AI_OP_WIDTH) {
        width = value;
        return;
    }
    assert(offset == AI_OP_CONTROL);
    if (value == AI_TILE_ABORT || value == AI_TILE_CLEAR) {
        op_status = 0;
        return;
    }
    assert(value == AI_TILE_START && op_count >= 1 && op_count <= 4096);
    if (fail_next == 1) {
        fail_next = 0;
        op_status = AI_TILE_ERROR;
        return;
    }
    if (hold_busy == 1) {
        op_status = AI_TILE_BUSY;
        return;
    }
    int maximum = -128;
    op_best = 0;
    for (unsigned i = 0; i < op_count; ++i) {
        if (op_code == AI_OP_U8_Q17) {
            activation[destination + i] = (uint8_t)((127u * activation[source + i] + 127u) / 255u);
        } else if (op_code == AI_OP_GATHER) {
            unsigned row = i / k, p = i % k, address = row_base[row] + offsets[p];
            assert(address < sizeof activation);
            unsigned word = row * 64 + p / 4, shift = p % 4 * 8;
            a[word] = (a[word] & ~(255u << shift)) | ((uint32_t)activation[address] << shift);
        } else if (op_code == AI_OP_AFFINE) {
            unsigned row = i / n, col = i % n, shift = op_configuration & 31;
            int64_t divisor = (int64_t)1 << shift;
            int64_t wide = (int64_t)c[row * 8 + col] +
                           (int64_t)signed_byte(bias_bytes[bias_base + col]) * divisor;
            int64_t scaled = wide >= 0 ? wide / divisor : -((-wide + divisor - 1) / divisor);
            int result = scaled > 127 ? 127 : scaled < -128 ? -128 : (int)scaled;
            if ((op_configuration & AI_OP_RELU) && result < 0)
                result = 0;
            assert(destination + row * stride + col < sizeof activation);
            activation[destination + row * stride + col] = (uint8_t)result;
        } else if (op_code == AI_OP_POOL) {
            unsigned channel = i % channels, position = i / channels;
            unsigned address = source + (position / width) * 2 * stride +
                               (position % width) * 2 * channels + channel;
            int result = -128;
            for (unsigned y = 0; y < 2; ++y)
                for (unsigned x = 0; x < 2; ++x) {
                    assert(address + y * stride + x * channels < sizeof activation);
                    int v = signed_byte(activation[address + y * stride + x * channels]);
                    if (v > result)
                        result = v;
                }
            activation[destination + i] = (uint8_t)result;
        } else {
            assert(op_code == AI_OP_ARGMAX);
            int v = signed_byte(activation[source + i]);
            if (i == 0 || v > maximum) {
                maximum = v;
                op_best = i;
            }
        }
    }
    if (op_code == AI_OP_U8_Q17)
        op_cycles = 3 * op_count;
    else if (op_code == AI_OP_GATHER)
        op_cycles = 3 * op_count + m * ((k + 3) / 4);
    else if (op_code == AI_OP_AFFINE)
        op_cycles = 7 * op_count;
    else if (op_code == AI_OP_POOL)
        op_cycles = 9 * op_count;
    else
        op_cycles = 2 * op_count;
    op_status = AI_TILE_DONE;
}

int main(int argc, char **argv)
{
    uint8_t pixels[784] = {0};
    ai_init();
    const char *path = getenv("AI_MMIO_TRACE");
    if (path) {
        mmio = fopen(path, "w");
        assert(mmio);
    }
    // Boot prepares the complete model before the first HTTP inference. It
    // must neither consume a dummy input nor execute a numerical command.
    ai_status_t prepared;
    unsigned prepare_slices = 0;
    while ((prepared = ai_prepare(1)) == AI_BUSY) {
        ai_job_t *blocked;
        assert(++prepare_slices < 10000);
        assert(ai_submit(ai_model_find("mnist"), (ai_input_t){pixels, 784}, "fpga", 1, &blocked) ==
                   AI_BUSY &&
               !blocked);
    }
    assert(prepared == AI_OK && weight_writes == 11060 && bias_writes == 60);
    assert(weight_tag && bias_tag && activation_writes == 0 && load_commands == 0);
    assert(ai_prepare(10000) == AI_OK && weight_writes == 11060 && bias_writes == 60);
    while (fread(pixels, 1, 784, stdin) == 784) {
        activation_reads = activation_writes = 0;
        weight_writes = bias_writes = load_commands = 0;
        unsigned was_cached = weight_tag != 0 && bias_tag != 0;
        ai_job_t *job, *other;
        assert(ai_submit(ai_model_find("mnist"), (ai_input_t){pixels, 784}, "fpga", 0, &job) ==
               AI_OK);
        assert(ai_submit(ai_model_find("mnist"), (ai_input_t){pixels, 784}, "fpga", 0, &other) ==
                   AI_BUSY &&
               !other);
        if (argc == 2) {
            trace = fopen(argv[1], "wb");
            assert(trace);
            trace_stage = 0;
        }
        unsigned iterations = 0;
        while (job->state == AI_JOB_RUNNING && iterations++ < 100000)
            ai_step(1);
        assert(job->state == AI_JOB_DONE && job->status == AI_OK && job->output.size == 10);
        assert(job->accelerated_macs == 281640 && job->accelerator_cycles == 204086 &&
               job->mac_cycles == 9644 && job->operator_cycles == 172322 &&
               job->model_load_cycles == 22120 && load_commands == 31);
        assert(job->model_cache_hit == was_cached);
        assert(weight_writes == (was_cached ? 0 : 11060));
        assert(bias_writes == (was_cached ? 0 : 60));
        assert(job->model_upload_words == weight_writes && job->bias_upload_words == bias_writes);
        assert(job->accelerator_clock_hz == 100000000);
        assert(job->has_classification);
        unsigned expected_class = 0;
        for (unsigned i = 1; i < 10; ++i)
            if ((int8_t)job->storage.bytes[i] > (int8_t)job->storage.bytes[expected_class])
                expected_class = i;
        assert(job->predicted_class == expected_class);
        assert(activation_reads == 3 && activation_writes == 196);
        if (trace) {
            assert(trace_stage == 8);
            fclose(trace);
            trace = NULL;
        }
        assert(fwrite(job->output.data, 1, 10, stdout) == 10);
        ai_release(job);
    }
    if (mmio) {
        fclose(mmio);
        mmio = NULL;
    }
    ai_job_t *job;
    assert(ai_submit(ai_model_find("mnist"), (ai_input_t){pixels, 784}, "fpga", 0, &job) == AI_OK);
    ai_step(1);
    ai_release(job);
    assert(ai_submit(ai_model_find("mnist"), (ai_input_t){pixels, 784}, "fpga", 0, &job) == AI_OK);
    ai_release(job);
    /* Verify ownership cleanup during tensor, B loader and MAC execution. */
    for (unsigned engine = 1; engine <= 3; ++engine) {
        hold_busy = engine;
        assert(ai_submit(ai_model_find("mnist"), (ai_input_t){pixels, 784}, "fpga", 0, &job) ==
               AI_OK);
        for (unsigned i = 0; status != 1 && op_status != 1 && i < 1000; ++i)
            ai_step(1);
        assert(status == 1 || op_status == 1);
        ai_release(job);
        assert(status == 0 && op_status == 0);
        assert(ai_submit(ai_model_find("mnist"), (ai_input_t){pixels, 784}, "fpga", 0, &job) ==
               AI_OK);
        for (unsigned i = 0; status != 1 && op_status != 1 && i < 1000; ++i)
            ai_step(1);
        assert(status == 1 || op_status == 1);
        ai_step(5000);
        assert(job->state == AI_JOB_DONE && job->status == AI_TIMEOUT && status == 0 &&
               op_status == 0);
        ai_release(job);
        hold_busy = 0;
        fail_next = engine;
        assert(ai_submit(ai_model_find("mnist"), (ai_input_t){pixels, 784}, "fpga", 0, &job) ==
               AI_OK);
        for (unsigned i = 0; job->state == AI_JOB_RUNNING && i < 1000; ++i)
            ai_step(1);
        assert(job->state == AI_JOB_DONE && job->status == AI_ERROR && status == 0 &&
               op_status == 0);
        ai_release(job);
    }
    // A software runtime restart keeps hardware tags; hardware reset/tag loss,
    // changed identity and interrupted cold loads must all trigger full reload.
    for (unsigned scenario = 0; scenario < 5; ++scenario) {
        ai_init();
        if (scenario == 1)
            weight_tag = 0;
        if (scenario == 2)
            bias_tag = 0;
        if (scenario == 3)
            weight_tag ^= 1;
        if (scenario == 4) {
            weight_tag = 0;
            assert(ai_submit(ai_model_find("mnist"), (ai_input_t){pixels, 784}, "fpga", 0, &job) ==
                   AI_OK);
            ai_step(1);
            assert(!weight_tag && !bias_tag);
            ai_release(job);
        }
        weight_writes = bias_writes = 0;
        assert(ai_submit(ai_model_find("mnist"), (ai_input_t){pixels, 784}, "fpga", 0, &job) ==
               AI_OK);
        for (unsigned i = 0; job->state == AI_JOB_RUNNING && i < 100000; ++i)
            ai_step(1);
        assert(job->state == AI_JOB_DONE && job->status == AI_OK);
        assert(job->model_cache_hit == (scenario == 0));
        assert(weight_writes == (scenario == 0 ? 0 : 11060));
        assert(bias_writes == (scenario == 0 ? 0 : 60));
        ai_release(job);
    }
    // A startup timeout synchronously cancels the partial upload. Preparation
    // remains terminal until a new initialization, which safely starts again.
    ai_init();
    weight_tag = 0;
    assert(ai_prepare(1) == AI_BUSY);
    assert(ai_prepare(5001) == AI_TIMEOUT);
    assert(ai_prepare(5002) == AI_TIMEOUT && !weight_tag && !bias_tag);
    ai_init();
    prepare_slices = 0;
    while ((prepared = ai_prepare(1)) == AI_BUSY)
        assert(++prepare_slices < 10000);
    assert(prepared == AI_OK && weight_tag && bias_tag);
    weight_writes = bias_writes = 0;
    assert(ai_submit(ai_model_find("mnist"), (ai_input_t){pixels, 784}, "fpga", 1, &job) == AI_OK);
    while (job->state == AI_JOB_RUNNING)
        ai_step(2);
    assert(job->status == AI_OK && job->model_cache_hit && !weight_writes && !bias_writes);
    ai_release(job);
    return 0;
}
