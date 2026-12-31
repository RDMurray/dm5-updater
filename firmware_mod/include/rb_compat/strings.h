#ifndef DM5_RB_STRINGS_H
#define DM5_RB_STRINGS_H
#include <stddef.h>
int dm5_strcasecmp(const char *a, const char *b);
static inline int strcasecmp(const char *a, const char *b) {
    return dm5_strcasecmp(a, b);
}
#endif
