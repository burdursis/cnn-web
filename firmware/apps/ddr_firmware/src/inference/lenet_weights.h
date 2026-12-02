/* Module: Lossless parameter export interface. Layer descriptors describe OIHW/OI weights and NHWC
 * activation shapes. */
#ifndef LENET_WEIGHTS_H
#define LENET_WEIGHTS_H
#include <stdint.h>

typedef struct {
    const int8_t *weights, *biases;
    uint16_t in_h, in_w, in_c, out_c, kernel, out_h, out_w;
} lenet_layer_t;

extern const lenet_layer_t lenet_layers[5];
extern const char lenet_parameters_sha256[];
#endif
