#ifndef DM5_RB_STDIO_H
#define DM5_RB_STDIO_H
#include <stddef.h>
#include <stdarg.h>
extern int update_snprintf(char *buf, size_t sz, const char *fmt, ...);
#define snprintf update_snprintf
#ifndef SEEK_SET
#define SEEK_SET 0
#define SEEK_CUR 1
#define SEEK_END 2
#endif
#ifndef EOF
#define EOF (-1)
#endif
#endif
