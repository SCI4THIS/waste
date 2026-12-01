/* Freestanding WebAssembly XZ stream decoder wrapping upstream xz-embedded. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "xz.h"

#define XZAUX_IN_BUF_SIZE (256u * 1024u)
#define XZAUX_OUT_BUF_SIZE (1024u * 1024u)
#define XZAUX_DICT_MAX (64u << 20)

__attribute__((import_module("env"), import_name("input_chunk")))
extern uint32_t input_chunk(uint8_t *buf, uint32_t buflen);

__attribute__((import_module("env"), import_name("output_chunk")))
extern void output_chunk(const uint8_t *buf, uint32_t buflen);

static uint8_t xzaux_in_buf[XZAUX_IN_BUF_SIZE];
static uint8_t xzaux_out_buf[XZAUX_OUT_BUF_SIZE];

int xzaux_wasm_main(void) {
	struct xz_buf b;
	struct xz_dec *s;
	enum xz_ret ret;
	bool eof = false;

	xz_crc32_init();
	xz_crc64_init();

	s = xz_dec_init(XZ_DYNALLOC, XZAUX_DICT_MAX);
	if (!s) return 99;

	b.in = xzaux_in_buf;
	b.in_pos = 0;
	b.in_size = 0;
	b.out = xzaux_out_buf;
	b.out_pos = 0;
	b.out_size = sizeof(xzaux_out_buf);

	for (;;) {
		if (!eof && b.in_pos == b.in_size) {
			b.in_size = input_chunk(xzaux_in_buf, sizeof(xzaux_in_buf));
			b.in_pos = 0;
			if (b.in_size == 0) eof = true;
		}

		ret = xz_dec_catrun(s, &b, eof);

		if (b.out_pos == sizeof(xzaux_out_buf)) {
			output_chunk(xzaux_out_buf, (uint32_t)b.out_pos);
			b.out_pos = 0;
		}

		if (ret == XZ_OK) continue;

		if (ret == XZ_STREAM_END) {
			if (b.out_pos > 0) output_chunk(xzaux_out_buf, (uint32_t)b.out_pos);
			xz_dec_end(s);
			return 0;
		}

		xz_dec_end(s);
		return (int)ret;
	}
}
