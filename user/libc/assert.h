/* RDX: see stdio.h */
#undef assert
#ifdef NDEBUG
#define assert(x) ((void)0)
#else
#define assert(x) ((x) ? (void)0 : rdx_assert_failed(#x, __FILE__, __LINE__))
#endif
#ifdef __cplusplus
extern "C"
#endif
__attribute__((noreturn)) void rdx_assert_failed(const char *what, const char *file, int line);
