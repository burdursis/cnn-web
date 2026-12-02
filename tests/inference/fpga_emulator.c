/* Test-only MMIO oracle for both FPGA engines, never linked into firmware.
 * The production scheduler moves the same bytes and commands used on board;
 * this file supplies independent mathematical results for host verification.
 * Host accuracy is reported separately from physical FPGA measurements. */
#include <assert.h>
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include "inference/inference.h"
#include "inference/model_registry.h"
#include "inference/ai_tile_io.h"
static uint32_t a[512], b[512], m, n, k, status, cycles;
static int32_t c[64];
static FILE *trace;
static unsigned trace_stage;
static unsigned hold_busy, fail_next;
int ai_tile_present(void) { return 1; }
void ai_tile_trace(unsigned stage, const int8_t *data, unsigned count)
{
    if (!trace) return;
    assert(stage == trace_stage++);
    assert(fwrite(data, 1, count, trace) == count);
}
static int byte_at(const uint32_t *words, unsigned bank, unsigned index)
{
    unsigned value = (words[bank * 64 + index / 4] >> (index % 4 * 8)) & 255;
    return value < 128 ? (int)value : (int)value - 256;
}
uint32_t ai_tile_read(uint32_t offset)
{
    if (offset == 0x10) return status;
    if (offset == 0x20) return cycles;
    assert(offset >= 0x3000 && offset < 0x3100 && !(offset & 3));
    return (uint32_t)c[(offset - 0x3000) / 4];
}
void ai_tile_write(uint32_t offset, uint32_t value)
{
    if (offset >= 0x1000 && offset < 0x1800) { a[(offset - 0x1000) / 4] = value; return; }
    if (offset >= 0x2000 && offset < 0x2800) { b[(offset - 0x2000) / 4] = value; return; }
    if (offset == 0x14) { m = value; return; }
    if (offset == 0x18) { n = value; return; }
    if (offset == 0x1c) { k = value; return; }
    assert(offset == 0x0c);
    if (value == 4 || value == 2) { status = 0; return; }
    assert(value == 1 && m && m <= 8 && n && n <= 8 && k && k <= 256);
    if (fail_next == 2) { fail_next = 0; status = 4; return; }
    if (hold_busy == 2) { status = 1; return; }
    memset(c, 0, sizeof c);
    for (unsigned row = 0; row < m; ++row) for (unsigned col = 0; col < n; ++col)
        for (unsigned p = 0; p < k; ++p) c[row * 8 + col] += byte_at(a, row, p) * byte_at(b, col, p);
    cycles = k + 1; status = 2;
}

/* Test-only mathematical oracle for the separate numerical-operator peripheral.
 * It is never compiled into target firmware. */
static uint32_t op_input[256], op_bias[64], op_output[256];
static unsigned op_code, op_count, op_configuration, op_status, op_cycles, op_best;
uint32_t ai_ops_read(uint32_t offset)
{
    if (offset == AI_OP_STATUS) return op_status;
    if (offset == AI_OP_CYCLES) return op_cycles;
    if (offset == AI_OP_ARGMAX_INDEX) return op_best;
    assert(offset >= AI_OP_OUTPUT && offset < AI_OP_OUTPUT + 1024 && !(offset & 3));
    return op_output[(offset - AI_OP_OUTPUT) / 4];
}
/* Decode packed bytes without relying on host plain-char signedness. */
static int signed_byte(uint32_t word, unsigned lane)
{
    unsigned value = (word >> (lane * 8)) & 255;
    return value < 128 ? (int)value : (int)value - 256;
}
void ai_ops_write(uint32_t offset, uint32_t value)
{
    if (offset >= AI_OP_INPUT && offset < AI_OP_INPUT + 1024) {
        op_input[(offset - AI_OP_INPUT) / 4] = value; return;
    }
    if (offset >= AI_OP_BIAS && offset < AI_OP_BIAS + 256) {
        op_bias[(offset - AI_OP_BIAS) / 4] = value; return;
    }
    if (offset == AI_OP_OPCODE) { op_code = value; return; }
    if (offset == AI_OP_COUNT) { op_count = value; return; }
    if (offset == AI_OP_CONFIG) { op_configuration = value; return; }
    assert(offset == AI_OP_CONTROL);
    if (value == AI_TILE_ABORT || value == AI_TILE_CLEAR) { op_status = 0; return; }
    assert(value == AI_TILE_START && op_count && op_count <= 1024);
    assert(op_code >= 1 && op_code <= 4);
    if (fail_next == 1) { fail_next = 0; op_status = AI_TILE_ERROR; return; }
    if (hold_busy == 1) { op_status = AI_TILE_BUSY; return; }
    int maximum = -128;
    op_best = 0;
    for (unsigned i = 0; i < op_count; ++i) {
        int result = 0;
        if (op_code == AI_OP_U8_Q17) {
            unsigned raw = (op_input[i / 4] >> (i % 4 * 8)) & 255;
            result = (int)((127u * raw + 127u) / 255u);
        } else if (op_code == AI_OP_AFFINE) {
            int32_t accumulator;
            memcpy(&accumulator, &op_input[i], sizeof accumulator);
            unsigned shift = op_configuration & 31;
            int64_t divisor = (int64_t)1 << shift;
            int64_t wide = accumulator + (int64_t)signed_byte(op_bias[i / 4], i % 4) * divisor;
            int64_t shifted = wide >= 0 ? wide / divisor : -((-wide + divisor - 1) / divisor);
            result = shifted > 127 ? 127 : shifted < -128 ? -128 : (int)shifted;
            if ((op_configuration & AI_OP_RELU) && result < 0) result = 0;
        } else if (op_code == AI_OP_MAX4) {
            result = -128;
            for (unsigned b = 0; b < 4; ++b) {
                int sample = signed_byte(op_input[i], b);
                if (sample > result) result = sample;
            }
        } else {
            result = signed_byte(op_input[i / 4], i % 4);
            if (i == 0 || result > maximum) { maximum = result; op_best = i; }
        }
        op_output[i / 4] &= ~(255u << (i % 4 * 8));
        op_output[i / 4] |= (uint32_t)(uint8_t)result << (i % 4 * 8);
    }
    op_cycles = op_count + 5;
    op_status = AI_TILE_DONE;
}
int main(int argc, char **argv)
{
    uint8_t pixels[784];
    ai_init();
    while (fread(pixels, 1, 784, stdin) == 784) {
        ai_job_t *job, *other;
        assert(ai_submit(ai_model_find("mnist"), (ai_input_t){pixels, 784}, "fpga", 0, &job) == AI_OK);
        assert(ai_submit(ai_model_find("mnist"), (ai_input_t){pixels, 784}, "fpga", 0, &other) == AI_BUSY && !other);
        if (argc == 2) { trace = fopen(argv[1], "wb"); assert(trace); trace_stage = 0; }
        unsigned iterations = 0;
        while (job->state == AI_JOB_RUNNING && iterations++ < 100000) ai_step(1);
        assert(job->state == AI_JOB_DONE && job->status == AI_OK && job->output.size == 10);
        assert(job->accelerated_macs == 281640 && job->accelerator_cycles == 16867 && job->mac_cycles == 9644 && job->operator_cycles == 7223);
        assert(job->accelerator_clock_hz == 100000000);
        assert(job->has_classification);
        unsigned expected_class = 0;
        for (unsigned i = 1; i < 10; ++i)
            if ((int8_t)job->storage.bytes[i] > (int8_t)job->storage.bytes[expected_class]) expected_class = i;
        assert(job->predicted_class == expected_class);
        if (trace) { assert(trace_stage == 8); fclose(trace); trace = NULL; }
        assert(fwrite(job->output.data, 1, 10, stdout) == 10); ai_release(job);
    }
    ai_job_t *job;
    assert(ai_submit(ai_model_find("mnist"), (ai_input_t){pixels,784}, "fpga", 0, &job) == AI_OK);
    ai_step(1); ai_release(job);
    assert(ai_submit(ai_model_find("mnist"), (ai_input_t){pixels,784}, "fpga", 0, &job) == AI_OK);
    ai_release(job);
    /* Verify ownership cleanup while either independent engine is active. */
    for (unsigned engine = 1; engine <= 2; ++engine) {
        hold_busy = engine;
        assert(ai_submit(ai_model_find("mnist"), (ai_input_t){pixels,784}, "fpga", 0, &job) == AI_OK);
        for (unsigned i = 0; status != 1 && op_status != 1 && i < 1000; ++i) ai_step(1);
        assert(status == 1 || op_status == 1); ai_release(job);
        assert(status == 0 && op_status == 0);
        assert(ai_submit(ai_model_find("mnist"), (ai_input_t){pixels,784}, "fpga", 0, &job) == AI_OK);
        for (unsigned i = 0; status != 1 && op_status != 1 && i < 1000; ++i) ai_step(1);
        assert(status == 1 || op_status == 1); ai_step(5000);
        assert(job->state == AI_JOB_DONE && job->status == AI_TIMEOUT && status == 0 && op_status == 0);
        ai_release(job); hold_busy = 0; fail_next = engine;
        assert(ai_submit(ai_model_find("mnist"), (ai_input_t){pixels,784}, "fpga", 0, &job) == AI_OK);
        for (unsigned i = 0; job->state == AI_JOB_RUNNING && i < 1000; ++i) ai_step(1);
        assert(job->state == AI_JOB_DONE && job->status == AI_ERROR && status == 0 && op_status == 0);
        ai_release(job);
    }
    return 0;
}
