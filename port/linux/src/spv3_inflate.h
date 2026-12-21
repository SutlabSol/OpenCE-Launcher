#ifndef __SPV3_INFLATE_H
#define __SPV3_INFLATE_H

int spv3_inflate_raw_cb(
	int (*read_cb)(void *ctx, void *buf, unsigned long cap, unsigned long *out_read),
	int (*write_cb)(void *ctx, const void *buf, unsigned long len),
	void *ctx);

unsigned long spv3_crc32_update(unsigned long crc, const void *buf, unsigned long len);

#endif /* __SPV3_INFLATE_H */
