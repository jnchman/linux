/* SPDX-License-Identifier: GPL-2.0-only */
/* Only the hardware/IPC boundary is mocked. The test uses real session types. */
struct ave_dev {
	struct ave_ctx *sessions[AVE_MAX_SESSIONS];
	u32 next_client, text_crc, data_crc;
	dma_addr_t extra0_dma;
	struct ave_buf config_shared;
	const struct ave_fw_layout *layout;
	const struct ave_variant *variant;
	enum ave_fw_state fw_state;
	void *dev;
	struct apple_ave_dma_faults *dma_faults;
	unsigned long mctf_pool_flags;
	struct ave_buf mctf_pool[AVE_MCTF_BUFS];
	struct ave_buf mctf_pool_in[AVE_MCTF_IN_BUFS];
	struct ave_buf mctf_pool_out[AVE_MCTF_OUT_BUFS];
	u32 mctf_pool_crc;
	bool mctf_pool_crc_valid;
	bool witness_unusable;
	u32 mctf_pool_changed;
};

#ifndef TEST_BASELINE
#include <linux/videodev2.h>
#include <stddef.h>

struct file {
	struct ave_ctx *ctx;
};

struct vb2_queue {
	struct ave_ctx *priv;
	unsigned int type, count;
};

struct v4l2_ctrl_handler { int unused; };

struct v4l2_ctrl {
	struct v4l2_ctrl_handler *handler;
	u32 id;
	s32 val;
};

struct device;
#define container_of(ptr, type, member) ((type *)((char *)(ptr) - offsetof(type, member)))
#define ave_file_to_ctx(file) ((file)->ctx)
#define v4l2_m2m_get_vq(queues, type) (&(queues)[V4L2_TYPE_IS_OUTPUT(type)])
#define vb2_is_busy(q) ((q)->count != 0)
#define vb2_get_num_buffers(q) ((q)->count)
#define vb2_get_drv_priv(q) ((q)->priv)
#define WRITE_ONCE(x, value) ((x) = (value))
#define SZ_64K 65536U
#define SZ_32M (32 * SZ_1M)
#define PAGE_ALIGN(x) ALIGN((x), SZ_16K)
#define roundup_pow_of_two(x) (1UL << (64 - __builtin_clzl((x) - 1UL)))
#define DIV_ROUND_UP_ULL DIV_ROUND_UP
static inline u32 DIV_ROUND_CLOSEST(u32 x, u32 y)
{
	return (x + y / 2) / y;
}

static inline u32 rounddown(u32 x, u32 y)
{
	return x / y * y;
}

#define min(x, y) min_t(u32, x, y)
#define clamp(x, lo, hi) min(max(x, lo), hi)
#define clamp_t(t, x, lo, hi) clamp((t)(x), lo, hi)
#define dev_info_ratelimited dev_info

static int ave_s_ctrl(struct v4l2_ctrl *ctrl);

static int v4l2_ctrl_s_ctrl(struct v4l2_ctrl *ctrl, s32 value)
{
	if (ctrl->val == value)
		return 0;
	ctrl->val = value;
	return ave_s_ctrl(ctrl);
}

#define v4l2_ctrl_g_ctrl(ctrl) ((ctrl)->val)
#endif

struct ave_ctx {
#ifndef TEST_BASELINE
	struct { struct vb2_queue m2m_ctx[2]; } fh;
	struct v4l2_ctrl_handler hdl;
	struct v4l2_ctrl *hevc_profile_ctrl;
	struct v4l2_pix_format_mplane src_fmt, dst_fmt;
	struct v4l2_fract timeperframe;
	u32 h264_profile, h264_min_qp, h264_max_qp, h264_level;
	u32 hevc_profile, hevc_min_qp, hevc_max_qp, hevc_level;
	u32 bitrate, bitrate_mode, quality, gop_size, b_frames;
	bool hevc_profile_auto, colorimetry_set, prioritize_speed, force_key_frame;
#endif
	struct ave_dev *ave;
	struct ave_session *sess;
	u64 fps_now;
	u32 bitrate_peak;
	int ready;
};

static inline u64 ave_fps_pack(u32 num, u32 den)
{
	return ((u64)num << 32) | den;
}

static inline void ave_live_fps(const struct ave_ctx *ctx, u32 *num, u32 *den)
{
	const struct ave_params *p = &ctx->sess->p;
	u64 packed = READ_ONCE(ctx->fps_now);

	if (packed) {
		u32 n = packed >> 32;
		u32 d = packed;

		if (n && d) {
			*num = n;
			*den = d;
			return;
		}
	}
	*num = p->fps_num;
	*den = p->fps_den;
}

struct vb2_v4l2_buffer {
	struct vb2_buffer { int unused; } vb2_buf;
};

static struct ave_vb2_mem *ave_vb2_get(struct vb2_buffer *vb)
{
	assert(vb);
	return NULL;
}
static void ave_vb2_put(void *mem) { assert(!mem); }

static u8 wire[0x1c000 + 32];
static size_t wire_len;
static unsigned int submissions;
static u64 next_dma = 0x10002000000ULL;
static unsigned int alloc_count, free_count;
static void ave_free(struct ave_dev *ave, struct ave_buf *buf)
{
	if (buf->cpu)
		free_count++;
	memset(buf, 0, sizeof(*buf));
}

static int ave_alloc_padded(struct ave_dev *ave, struct ave_buf *buf,
			    size_t size, size_t alloc, unsigned long attrs)
{
	assert(size);
	buf->size = size;
	buf->alloc = ALIGN(max(size, alloc), SZ_16K);
	buf->dma = next_dma;
	next_dma += ALIGN(buf->alloc, 0x100000);
	buf->attrs = attrs;
	buf->cpu = (void *)1;
	alloc_count++;
	return 0;
}

static void *ave_ipc_cmd(struct ave_dev *ave, unsigned int buf, size_t len)
{
	assert(len <= sizeof(wire) - 32);
	memset(wire, 0, len);
	memset(wire + len, 0xa5, 32);
	wire_len = len;
	return wire;
}

static int ave_ipc_submit(struct ave_dev *ave, unsigned int buf, size_t len,
			  u64 timeout, bool reply)
{
	assert(len == wire_len);
	for (unsigned int i = 0; i < 32; i++)
		assert(wire[len + i] == 0xa5);
#ifdef TEST_PER_ABI
	put_unaligned_le64(timeout, wire + ave->layout->abi->timeout_offset);
	put_unaligned_le64(1234567, wire + ave->layout->abi->created_offset);
#else
	put_unaligned_le64(timeout, wire + AVE_CMD_TIMEOUT);
	put_unaligned_le64(1234567, wire + AVE_CMD_CREATED);
#endif
	submissions++;
	return 0;
}

static int ave_ipc_scalar_buf(struct ave_dev *ave)
{
	return 1;
}

static int ave_ipc_settle(struct ave_dev *ave, unsigned int ms)
{
	return 0;
}

static int ave_ipc_wait_ack(struct ave_dev *ave, unsigned int buf)
{
	return 0;
}

static void ave_debugfs_save(struct ave_dev *ave, enum ave_codec codec,
			     enum ave_image kind, const void *cmd, size_t len)
{
}
