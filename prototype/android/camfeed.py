#!/usr/bin/env python3
"""camfeed.py — test VM only: writes MJPEG frames into LordOS's "LordOS Android" v4l2loopback device, standing in for
lord-media (which in LordOS writes the real camera's frames there after the person allowed Android to use the
camera). Android 13's external camera HAL accepts MJPEG only (YUYV: "Init supported format list failed").

  camfeed.py /dev/videoN FRAMEDIR [fps]     FRAMEDIR holds f00000.jpg ... (all the same size)
"""
import fcntl, glob, os, struct, sys, time

VIDIOC_QUERYCAP = 0x80685600
VIDIOC_S_FMT = 0xc0d05605
V4L2_BUF_TYPE_VIDEO_OUTPUT = 2
MJPG = struct.unpack('<I', b'MJPG')[0]

def jpeg_size(b):
    i = 2
    while i < len(b):
        if b[i] != 0xFF: raise ValueError('bad jpeg')
        m = b[i + 1]
        if m in (0xC0, 0xC1, 0xC2):
            h, w = struct.unpack('>HH', b[i + 5:i + 9])
            return w, h
        i += 2 + struct.unpack('>H', b[i + 2:i + 4])[0]
    raise ValueError('no SOF')

dev, d = sys.argv[1], sys.argv[2]
fps = float(sys.argv[3]) if len(sys.argv) > 3 else 15
frames = [open(p, 'rb').read() for p in sorted(glob.glob(os.path.join(d, '*.jpg')))]
w, h = jpeg_size(frames[0])
fd = os.open(dev, os.O_RDWR)
cap = bytearray(104)
fcntl.ioctl(fd, VIDIOC_QUERYCAP, cap)
drv, card = cap[0:16].split(b'\0')[0], cap[16:48].split(b'\0')[0]
if drv != b'v4l2 loopback' or not (card == b'LordOS Android' or card.startswith(b'LordOS Android ')):
    sys.exit('not the LordOS Android loopback: %r %r' % (drv, card))
size = max(len(f) for f in frames) * 2
# struct v4l2_format: u32 type, then (after padding to 8) v4l2_pix_format; total 208 bytes
fmt = bytearray(208)
struct.pack_into('<I', fmt, 0, V4L2_BUF_TYPE_VIDEO_OUTPUT)
struct.pack_into('<IIIIII', fmt, 8, w, h, MJPG, 1, 0, size)   # width height pixelformat field(NONE) bpl sizeimage
fcntl.ioctl(fd, VIDIOC_S_FMT, fmt)
print('feeding %dx%d MJPEG at %g fps, %d frames' % (w, h, fps, len(frames)), flush=True)
i, t = 0, time.monotonic()
while True:
    os.write(fd, frames[i % len(frames)])
    i += 1
    t += 1 / fps
    time.sleep(max(0, t - time.monotonic()))
