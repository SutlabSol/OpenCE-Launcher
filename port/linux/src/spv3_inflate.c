#include "spv3_inflate.h"
#include "zlib_prefixed.h"

#include <stdlib.h>
#include <string.h>

enum { SPV3_INFLATE_BUF_SIZE = 65536 };

static int spv3_inflate_stream_with_window(
	int (*read_cb)(void *ctx, void *buf, unsigned long cap, unsigned long *out_read),
	int (*write_cb)(void *ctx, const void *buf, unsigned long len),
	void *ctx,
	int window_bits)
{
	unsigned char *in_buf;
	unsigned char *out_buf;
	z_stream strm;
	int init_rc;
	int eof = 0;
	int result = 0;

	if (!read_cb || !write_cb)
		return 0;

	in_buf = (unsigned char *)malloc(SPV3_INFLATE_BUF_SIZE);
	out_buf = (unsigned char *)malloc(SPV3_INFLATE_BUF_SIZE);
	if (!in_buf || !out_buf)
	{
		free(in_buf);
		free(out_buf);
		return 0;
	}

	memset(&strm, 0, sizeof(strm));
	init_rc = inflateInit2(&strm, window_bits);
	if (init_rc != Z_OK)
	{
		free(in_buf);
		free(out_buf);
		return 0;
	}

	for (;;)
	{
		int rc;

		if (strm.avail_in == 0 && !eof)
		{
			unsigned long got = 0;

			if (!read_cb(ctx, in_buf, SPV3_INFLATE_BUF_SIZE, &got))
				break;
			if (got == 0)
				eof = 1;
			strm.next_in = in_buf;
			strm.avail_in = (uInt)got;
		}

		strm.next_out = out_buf;
		strm.avail_out = SPV3_INFLATE_BUF_SIZE;
		rc = inflate(&strm, eof ? Z_FINISH : Z_NO_FLUSH);

		{
			unsigned long produced = (unsigned long)(SPV3_INFLATE_BUF_SIZE - strm.avail_out);

			if (produced > 0 && !write_cb(ctx, out_buf, produced))
				break;
		}

		if (rc == Z_STREAM_END)
		{
			result = 1;
			break;
		}
		if (rc != Z_OK && rc != Z_BUF_ERROR)
			break;
		if (eof && strm.avail_in == 0 && rc == Z_BUF_ERROR)
			break;
	}

	inflateEnd(&strm);
	free(in_buf);
	free(out_buf);
	return result;
}

int spv3_inflate_raw_cb(
	int (*read_cb)(void *ctx, void *buf, unsigned long cap, unsigned long *out_read),
	int (*write_cb)(void *ctx, const void *buf, unsigned long len),
	void *ctx)
{
	return spv3_inflate_stream_with_window(read_cb, write_cb, ctx, -MAX_WBITS);
}

unsigned long spv3_crc32_update(unsigned long crc, const void *buf, unsigned long len)
{
	return (unsigned long)crc32((uLong)crc, (const Bytef *)buf, (uInt)len);
}
