#ifndef _CRC_H
#define _CRC_H

#include <stddef.h>
#include <stdint.h>

uint32_t crc32(uint32_t crc, const void *data, size_t len);
uint64_t crc64(uint64_t crc, const void *data, size_t len);

#endif
