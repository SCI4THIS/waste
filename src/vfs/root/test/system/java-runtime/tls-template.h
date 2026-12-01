/* Private compiler/template probe ABI; this is not a guest pthread interface. */
#ifndef JAVA_PROBE_TLS_TEMPLATE_H
#define JAVA_PROBE_TLS_TEMPLATE_H
#ifdef __cplusplus
extern "C" {
#endif
void java_tls_observe(unsigned *out);
void java_tls_seed(unsigned amount);
unsigned java_tls_size(void);
unsigned java_tls_align(void);
void *java_tls_base(void);
#ifdef __cplusplus
}
#endif
#endif
