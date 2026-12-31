#ifndef EM1D_FREESTANDING_CTYPE_H
#define EM1D_FREESTANDING_CTYPE_H

static inline int isdigit(int c) { return c >= '0' && c <= '9'; }
static inline int isxdigit(int c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}
static inline int isspace(int c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; }
static inline int tolower(int c) { return (c >= 'A' && c <= 'Z') ? (c + 32) : c; }
static inline int toupper(int c) { return (c >= 'a' && c <= 'z') ? (c - 32) : c; }

#endif
