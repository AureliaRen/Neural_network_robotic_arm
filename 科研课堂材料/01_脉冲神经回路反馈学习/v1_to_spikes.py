# -*- coding: utf-8 -*-
import argparse
import struct
import sys
import time

if hasattr(sys.stdout, "reconfigure"):  # 防 GBK 控制台中文乱码
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")

MAGIC = 0x53504B31  # "SPK1"
VERSION = 1
DEFAULT_TOPIC = "/robot/input_spikes"
DEFAULT_ENDPOINT = "tcp://*:5566"  # ASYNC_ROBOT_PUB_PORT; SNN 侧 SUB connect 127.0.0.1:5566
HDR = struct.Struct("<IIII")
SPIKE = struct.Struct("<iff")

NEURON_OF_STATE = {-1: 0, 0: 1, 1: 2}  # L/C/R → N0/N1/N2, LOST 不放电
BASE_HZ = 20.0
ERR_GAIN_HZ = 90.0
MAX_HZ = 110.0


def parse_v1(line):
    """一行 V1 包 → dict, 非法返回 None。"""
    if not line.startswith("V1,"):
        return None
    f = line.split(",")
    if len(f) != 9:
        return None
    try:
        return {"seq": int(f[1]), "state": int(f[2]), "err": int(f[3]),
                "cx": int(f[4]), "cy": int(f[5]), "pix": int(f[6])}
    except ValueError:
        return None


def encode_window(state, err_milli, t0, dt):
    neuron = NEURON_OF_STATE.get(state)
    if neuron is None:
        return []
    hz = min(BASE_HZ + ERR_GAIN_HZ * min(abs(err_milli), 1000) / 1000.0, MAX_HZ)
    k = int(round(hz * dt))
    return [(neuron, t0 + (i + 0.5) * dt / k) for i in range(k)] if k else []


def pack_head(t_step, spike_count):
    return HDR.pack(MAGIC, VERSION, t_step & 0xFFFFFFFF, spike_count)


def pack_body(spikes, basetimestep):
    return b"".join(SPIKE.pack(n, t, basetimestep) for n, t in spikes)


def source_serial(port):
    import serial
    ser = serial.Serial(port, 115200, timeout=1.0)  # USB CDC 忽略波特率
    print("listening on", port, "... (Ctrl+C to stop)")
    try:
        while True:
            yield ser.readline().decode("ascii", "ignore").strip()
    finally:
        ser.close()


def source_loopback():
    scenario = [(-1, 900), (-1, 400), (0, 30), (0, 60), (1, 500),
                (1, 950), (2, 0), (-1, 200), (0, 10), (2, 0)]
    print("loopback: 10 frames synthetic V1")
    for i, (st, err) in enumerate(scenario):
        yield "V1,%d,%d,%d,%d,%d,%d,3,0" % (i, st, err, 80 + i, 120, 1500)


class ZmqPublisher:
    def __init__(self, endpoint, topic, bind=True):
        import zmq
        self.sock = zmq.Context.instance().socket(zmq.PUB)
        (self.sock.bind if bind else self.sock.connect)(endpoint)
        self.topic = topic
        self.sent = 0

    def publish(self, t_step, spikes, basetimestep):
        import zmq
        has_body = len(spikes) > 0
        self.sock.send_string(self.topic, flags=zmq.SNDMORE)  # 三帧 multipart, 少 SNDMORE 会变两条独立消息
        self.sock.send(pack_head(t_step, len(spikes)),
                       flags=zmq.SNDMORE if has_body else 0)
        if has_body:
            self.sock.send(pack_body(spikes, basetimestep))
        self.sent += 1


def make_subscriber(endpoint, topic):
    import zmq
    sub = zmq.Context.instance().socket(zmq.SUB)
    sub.connect(endpoint)
    sub.setsockopt_string(zmq.SUBSCRIBE, topic)
    time.sleep(0.5)  # slow joiner: 订阅生效需要时间
    return sub


def verify_receive(sub, topic, n_expect, timeout=3.0):
    """回读逐批校验线格式, 返回通过批数。"""
    import zmq
    ok = 0
    deadline = time.time() + timeout
    while ok < n_expect and time.time() < deadline:
        try:
            frames = sub.recv_multipart(flags=zmq.NOBLOCK)
        except zmq.Again:
            time.sleep(0.02)
            continue
        if len(frames) != 3 or frames[0].decode("utf-8", "ignore") != topic:
            print("  [BAD] frame count/topic:", len(frames), frames[:1])
            continue
        head, body = frames[1], frames[2]
        magic, ver, t_step, count = HDR.unpack(head)
        if (magic != MAGIC or ver != VERSION or len(head) != HDR.size
                or len(body) != count * SPIKE.size):
            print("  [BAD] header/len:", magic, ver, len(head), len(body), count)
            continue
        neurons = set()
        for i in range(count):
            n, t, bts = SPIKE.unpack_from(body, i * SPIKE.size)
            neurons.add(n)
        if not neurons <= set(NEURON_OF_STATE.values()):
            print("  [BAD] neuron id out of range:", neurons)
            continue
        ok += 1
        print("  [OK] step=%-3d spikes=%-2d neurons=%s" % (t_step, count, sorted(neurons)))
    sub.close(0)
    return ok


def main():
    ap = argparse.ArgumentParser(description="V1 串口包 → SNN 脉冲编码翻译程序")
    ap.add_argument("port", nargs="?", default=None)
    ap.add_argument("--loopback", action="store_true")
    ap.add_argument("--stdout", action="store_true")
    ap.add_argument("--endpoint", default=DEFAULT_ENDPOINT)
    ap.add_argument("--topic", default=DEFAULT_TOPIC)
    ap.add_argument("--connect", action="store_true", help="PUB 用 connect(默认 bind)")
    args = ap.parse_args()
    if not args.loopback and not args.port:
        ap.error("需要串口号或 --loopback")

    lines = source_loopback() if args.loopback else source_serial(args.port)
    pub = None
    if not args.stdout:
        pub = ZmqPublisher(args.endpoint, args.topic, bind=not args.connect)
        mode = "(bind)" if not args.connect else "(connect)"
        print("publishing →", args.endpoint, args.topic, mode)
    sub = None
    if args.loopback and not args.stdout:
        sub = make_subscriber(args.endpoint.replace("*", "127.0.0.1"), args.topic)
        print("subscriber ready")

    n = bad = 0
    t_step = 0
    last_t = None
    base_t = None  # 真机模式: 首包到达时刻=仿真时间 0 点(不能用 perf_counter 绝对值, 见头注 2)
    total_spikes = 0
    hist = {0: 0, 1: 0, 2: 0}
    NAME = {0: "N0/LEFT", 1: "N1/CENTER", 2: "N2/RIGHT"}
    try:
        for line in lines:
            pkt = parse_v1(line)
            if pkt is None:
                if line:
                    bad += 1
                continue
            if args.loopback:
                now = n / 30.0
                dt = 1.0 / 30
            else:
                raw = time.perf_counter()
                if base_t is None:
                    base_t = raw  # 首包对齐 t=0
                    dt = 1.0 / 30
                else:
                    dt = min(max(raw - last_t, 0.001), 0.5)
                last_t = raw
                now = raw - base_t
            spikes = encode_window(pkt["state"], pkt["err"], now, dt)
            n += 1
            t_step += 1
            total_spikes += len(spikes)
            for sp in spikes:
                hist[sp[0]] += 1
            if pub is not None and spikes:
                pub.publish(t_step, spikes, dt)
            tgt = NAME.get(NEURON_OF_STATE.get(pkt["state"], -1), "LOST/静默")
            hz = (len(spikes) / dt) if spikes else 0.0
            print("#%-6d state=%+d %-9s → %-9s %2d spikes (%4.0fHz)  cum: %d批/%d脉"
                  % (pkt["seq"], pkt["state"], "LOST" if pkt["state"] == 2 else "", tgt,
                     len(spikes), hz, t_step, total_spikes))
                        # 额外输出给 C++ 读取的方向，必须立即刷新
            if args.stdout and pkt["state"] in (-1, 0, 1, 2):
                print("DIR,%d" % pkt["state"], flush=True)
    except KeyboardInterrupt:
        pass
    print("\ndone: %d packets (%d malformed), %d batches, %d spikes  hist=%s"
          % (n, bad, t_step, total_spikes, hist))

    if sub is not None:
        print("\nroundtrip verify: receiving back... (expect %d batches)" % pub.sent)
        ok = verify_receive(sub, args.topic, pub.sent)
        print("roundtrip:", "PASS" if ok == pub.sent else "FAIL (%d/%d)" % (ok, pub.sent))


if __name__ == "__main__":
    main()
