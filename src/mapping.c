#include "extinspect.h"

#include <errno.h>
#include <stdlib.h>

int append_range(struct file_mapping *mapping, struct map_range range)
{
    if (mapping->count == mapping->capacity) {
        if (mapping->capacity > SIZE_MAX / sizeof(range) / 2)
            return ENOMEM;
        size_t next = mapping->capacity == 0 ? 16 : mapping->capacity * 2;
        struct map_range *ranges = realloc(mapping->ranges, next * sizeof(range));
        if (ranges == NULL)
            return ENOMEM;
        mapping->ranges = ranges;
        mapping->capacity = next;
    }
    mapping->ranges[mapping->count++] = range;
    return 0;
}
