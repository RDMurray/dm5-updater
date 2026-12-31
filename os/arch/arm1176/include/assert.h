#ifndef EM1D_FREESTANDING_ASSERT_H
#define EM1D_FREESTANDING_ASSERT_H

#ifdef __cplusplus
extern "C" {
#endif
void abort(void);
#ifdef __cplusplus
}
#endif

#define assert(expr) ((expr) ? (void)0 : abort())

#endif
