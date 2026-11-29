<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
<!-- Copyright 2026 the ScarletNX contributors -->
# Video decode and its hardware paths

A game's video reaches the runtime as NVDEC jobs. The runtime decodes H.264, VP8 and VP9 with FFmpeg's libavcodec on
the CPU, and writes each picture into the job's surface on the GPU, where VIC composes it. H.264 can go to Vulkan
Video with the experimental `vulkan_video` setting, and AV1 goes through VideoToolbox on macOS. No other hardware
decoder is in the tree.

## The job

A channel of `host1x` carries the job. A write of `NVDEC_EXECUTE` to the channel's method register calls
`nvdec_execute` on the channel's worker, and the submit returns before the work runs
(`src/nx/gpu/video/host1x.c`).

`nvdec_execute` reads `NVDEC_SET_CODEC_ID` and `NVDEC_FRAME_STATS_OFFSET`, then the job of that codec
(`src/nx/gpu/video/nvdec.c`). H.264 reads the picture info, the bitstream and the luma and chroma surface offsets.
VP9 reads the probability table and the bitstream. VP8 reads the frame width, the height and the tag.

## The codecs

| Codec | Who decodes it | Notes |
| --- | --- | --- |
| H.264 | FFmpeg, or Vulkan Video | Vulkan Video only with `vulkan_video`, and only H.264 |
| VP8 | FFmpeg | the frame's width, height and tag come from the job |
| VP9 | FFmpeg | four slice threads, and always the CPU |
| H.265 | nobody | the job fails |
| AV1 | VideoToolbox on macOS | `native_video_vt.c`, not NVDEC |

The VP9 decoder runs four slice threads, and the code records 1.8 times on 1080p content with four tile columns, with
no further conditions (`nvdec.c`). Nothing else in the tree measures a decode's cost.

## Where the picture goes

`write_pic` writes the picture as NV12 planes in block linear layout into the surface that the job names, through
`renderer->nvdec_write`. The format is 4:2:0 only. The GPU owns the surface from then on, and VIC composes it
([VIC composition](vic.md)).

FFmpeg's own output frame is copied out and dropped on the CPU. Only the last buffer that FFmpeg starts is kept as
the picture.

## What the CPU does

The CPU does more than call the decoder. It takes the H.264 SPS and PPS out of the stream and writes them back for
libavcodec, and it rebuilds the VP9 headers (`vp9_rebuild.cpp`). Then libavcodec decodes, and the copy into the
surface runs on the CPU side of the renderer.

That work is what a hardware decoder removes, and it is why the decode path is a candidate for one.

## Vulkan Video

The `vulkan_video` setting is experimental and off by default. With it on, an H.264 job goes to
`src/nx/gpu/vk/nvdec.c` and Vulkan Video, and VP9 still runs on the CPU. The FFmpeg build carries
`--enable-vulkan --enable-hwaccel=h264_vulkan,av1_vulkan` on Windows and Linux (`cmake/ffmpeg.cmake`), and a driver
without `VK_KHR_video_decode_h264` takes the CPU path.

## VideoToolbox for AV1

On macOS, the `apple_video` setting selects VideoToolbox for AV1 (`native_video_vt.c`, chosen in
`native_video_decoder.c`). It is a separate decoder from NVDEC, and it is the only VideoToolbox path for video.

## What is not here

The FFmpeg build enables no VideoToolbox, VA-API, V4L2, Media Foundation or MediaCodec decoder. MediaCodec is a stub
that returns nothing (`src/android/bridge/hle_media.c`). So on Linux and on Windows the only hardware decode is
Vulkan Video for H.264, and on macOS the only one is VideoToolbox for AV1.

## The rule for a hardware decoder

Use the hardware unit where the host has one. Keep one software fallback for a codec or a format that the hardware
refuses, and log the path that ran, one time. Do not let a software path be the default where hardware exists, and do
not claim a saving without a measurement that names its share of a frame.

A decode is fast enough when its CPU time leaves the frame's budget alone. Measure that time before and after a
hardware path, on the same route and save.

## Credits

FFmpeg is LGPL-2.1-or-later. The NVDEC and host1x code is GPL-3.0-or-later, ported from Eden, and each file carries
its own credit line.
