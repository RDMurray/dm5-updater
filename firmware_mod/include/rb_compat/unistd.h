#ifndef DM5_RB_UNISTD_H
#define DM5_RB_UNISTD_H
#include <stddef.h>
#include <stdint.h>
typedef int32_t off_t;
typedef int32_t ssize_t;
#ifndef SEEK_SET
#define SEEK_SET 0
#define SEEK_CUR 1
#define SEEK_END 2
#endif
#endif
