/* Purpose: Test-only software substitute for the MAC peripheral. Production scheduling/packing/epilogues remain unchanged; this is not hardware accuracy. */
/* Test-only MMIO oracle, never compiled into firmware. The production model
 * scheduler/preprocessing/epilogues run unchanged; only the FPGA bus is replaced. */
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
    if (fail_next) { fail_next = 0; status = 4; return; }
    if (hold_busy) { status = 1; return; }
    memset(c, 0, sizeof c);
    for (unsigned row = 0; row < m; ++row) for (unsigned col = 0; col < n; ++col)
        for (unsigned p = 0; p < k; ++p) c[row * 8 + col] += byte_at(a, row, p) * byte_at(b, col, p);
    cycles = k + 1; status = 2;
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
        assert(job->accelerated_macs == 281640 && job->accelerator_cycles == 9644);
        assert(job->accelerator_clock_hz == 100000000);
        if (trace) { assert(trace_stage == 8); fclose(trace); trace = NULL; }
        assert(fwrite(job->output.data, 1, 10, stdout) == 10); ai_release(job);
    }
    ai_job_t *job;
    assert(ai_submit(ai_model_find("mnist"), (ai_input_t){pixels,784}, "fpga", 0, &job) == AI_OK);
    ai_step(1); ai_release(job);
    assert(ai_submit(ai_model_find("mnist"), (ai_input_t){pixels,784}, "fpga", 0, &job) == AI_OK);
    ai_release(job);
    hold_busy = 1;
    assert(ai_submit(ai_model_find("mnist"), (ai_input_t){pixels,784}, "fpga", 0, &job) == AI_OK);
    for (unsigned i = 0; status != 1 && i < 1000; ++i) ai_step(1);
    assert(status == 1); ai_release(job); assert(status == 0);
    assert(ai_submit(ai_model_find("mnist"), (ai_input_t){pixels,784}, "fpga", 0, &job) == AI_OK);
    for (unsigned i = 0; status != 1 && i < 1000; ++i) ai_step(1);
    assert(status == 1); ai_step(5000);
    assert(job->state == AI_JOB_DONE && job->status == AI_TIMEOUT && status == 0);
    ai_release(job); hold_busy = 0; fail_next = 1;
    assert(ai_submit(ai_model_find("mnist"), (ai_input_t){pixels,784}, "fpga", 0, &job) == AI_OK);
    for (unsigned i = 0; job->state == AI_JOB_RUNNING && i < 1000; ++i) ai_step(1);
    assert(job->state == AI_JOB_DONE && job->status == AI_ERROR && status == 0);
    ai_release(job);
    return 0;
}
