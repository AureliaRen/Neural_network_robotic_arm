
import sensor
import time

TRACK_THRESHOLD = (19, 100, -66, -19, 14, 64)
PIXELS_THRESHOLD = 300
OUTPUT_PERIOD_MS = 1300

sensor.reset()
sensor.set_pixformat(sensor.RGB565)
sensor.set_framesize(sensor.QVGA)
sensor.skip_frames(time=2000)
sensor.set_auto_gain(False)
sensor.set_auto_whitebal(False)

seq = 0
while True:
    t0 = time.ticks_ms()
    img = sensor.snapshot()
    blobs = img.find_blobs([TRACK_THRESHOLD], pixels_threshold=PIXELS_THRESHOLD,
                           area_threshold=PIXELS_THRESHOLD, merge=True, margin=5)
    if blobs:
        b = max(blobs, key=lambda b: b.pixels())
        cx, cy, px = b.cx(), b.cy(), b.pixels()
        err = (cx - img.width() / 2) / (img.width() / 2)
        state = 0 if abs(err) <= 0.08 else (-1 if err < 0 else 1)
        img.draw_rectangle(b.rect(), color=(255, 255, 255))
        img.draw_cross(cx, cy)
    else:
        state, err, cx, cy, px = 2, 0.0, 0, 0, 0

    print("V1,%d,%d,%d,%d,%d,%d,0,0" % (seq, state, int(err * 1000), cx, cy, px))
    seq += 1
    if OUTPUT_PERIOD_MS > 0:
        elapsed = time.ticks_diff(time.ticks_ms(), t0)
        if elapsed < OUTPUT_PERIOD_MS:
            time.sleep_ms(OUTPUT_PERIOD_MS - elapsed)
