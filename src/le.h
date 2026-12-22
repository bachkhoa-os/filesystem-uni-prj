#ifndef EXTINSPECT_LE_H
#define EXTINSPECT_LE_H

#include <stdint.h>

static inline uint16_t read_le16(const unsigned char *bytes)
{
    return (uint16_t)(bytes[0] | (uint16_t)bytes[1] << 8);
}

static inline uint32_t read_le32(const unsigned char *bytes)
{
    return (uint32_t)read_le16(bytes) | (uint32_t)read_le16(bytes + 2) << 16;
}

#endif
