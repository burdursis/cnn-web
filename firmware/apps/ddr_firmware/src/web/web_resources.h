/* Module: Read-only embedded-resource lookup. Arrays are generated from editable HTML/CSS/JS and authentic preset data. */
#ifndef WEB_RESOURCES_H
#define WEB_RESOURCES_H
#include <stddef.h>

typedef struct {
    const char *path, *type;
    const unsigned char *data;
    size_t size;
} web_resource_t;

const web_resource_t *web_resource_find(const char *path);
#endif
