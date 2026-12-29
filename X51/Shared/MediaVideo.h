// Compressed video packets for native media services. No platform objects or pointers cross this boundary.
// Every integer is little-endian, including on a host with another byte order. Headers have no padding.
// The caller keeps packet bytes stable during a call; accepted samples own their bytes before it returns.
#ifndef MEDIA_VIDEO_H
#define MEDIA_VIDEO_H

#include <stdint.h>

#define MEDIA_VIDEO_VERSION 1u
#define MEDIA_VIDEO_CONFIG_BYTES 24u
#define MEDIA_VIDEO_FRAME_BYTES 40u
#define MEDIA_VIDEO_LONGEST_CONFIG (64u << 10)
#define MEDIA_VIDEO_LONGEST_FRAME (8u << 20)
#define MEDIA_VIDEO_MOST_PARAMETERS 16u

enum MediaVideoCodec { MediaVideoH264 = 1, MediaVideoHEVC = 2 };
enum MediaVideoConfigFlags { MediaVideoAllowSoftware = 1 }; // hardware is always tried first
// A configuration is this header followed by parameterCount records: uint32_t length, then that
// many raw parameter-set NAL bytes, without padding or start codes. byteCount includes the header.
// nalLengthBytes is 1, 2 or 4: the big-endian length prefix on each NAL in a frame's payload.
// A seek or configuration change requires a new decoder. Unknown versions, flags and codecs fail.
typedef struct {
    uint32_t version, byteCount, codec, nalLengthBytes, parameterCount, flags;
} MediaVideoConfig;

enum MediaVideoFrameFlags { MediaVideoHasDecodeTime = 1, MediaVideoHasDuration = 2 };
// One complete access unit in decode order follows this header. byteCount includes the header.
// Times are signed ticks at a shared positive timescale <= INT32_MAX; absent fields must be zero.
// Presentation time is required; duration, when present, is nonnegative. No time has an epoch.
// NAL prefixes remain big-endian, as in the compressed sample; packet header words are little-endian.
// Backpressure consumes nothing: take output and retry the same packet. Output is presented by PTS.
typedef struct {
    uint32_t version, byteCount;
    int64_t presentationTime, decodeTime, duration;
    uint32_t timescale, flags;
} MediaVideoFrame;

#endif
