#!/usr/bin/env python3
"""Virtual FF_RUMBLE+FF_PERIODIC uinput bridge -> Pixel 10 Pro XL cs40l26_input (light, crisp low-gain pulses)."""
import errno
import fcntl
import glob
import os
import select
import signal
import struct
import sys
import threading
import time

EV_FF = 0x15
EV_UINPUT = 0x0101
UI_FF_UPLOAD = 1
UI_FF_ERASE = 2
FF_RUMBLE = 0x50
FF_PERIODIC = 0x51
FF_SINE = 0x5A
FF_GAIN = 0x60

UI_SET_EVBIT = 0x40045564
UI_SET_FFBIT = 0x4004556B
UI_DEV_SETUP = 0x405C5503
UI_DEV_CREATE = 0x5501
UI_DEV_DESTROY = 0x5502
UI_BEGIN_FF_UPLOAD = 0xC06855C8
UI_END_FF_UPLOAD = 0x406855C9
UI_BEGIN_FF_ERASE = 0xC00C55CA
UI_END_FF_ERASE = 0x400C55CB

EVIOCSFF = 0x40304580
EVIOCRMFF = 0x40044581

running = True


def on_sig(signum, frame):
    global running
    running = False


def find_cs40l26():
    for p in sorted(glob.glob("/sys/class/input/event*/device/name")):
        try:
            if open(p).read().strip() == "cs40l26_input":
                return "/dev/input/" + p.split("/")[4]
        except OSError:
            pass
    return None


class Cs40l26Player:
    def __init__(self, dev_path):
        self.dev_path = dev_path
        self.fd = os.open(dev_path, os.O_RDWR)
        self.lock = threading.Lock()
        self.cur_id = -1
        self.cur_gain = -1
        self._set_gain(0x2800)  # Default ~16% hardware gain (light & crisp)

    def _set_gain(self, gain):
        if gain == self.cur_gain:
            return
        try:
            os.write(self.fd, struct.pack("<qqHHi", 0, 0, EV_FF, FF_GAIN, gain))
            self.cur_gain = gain
        except OSError:
            pass

    def stop(self):
        with self.lock:
            if self.cur_id >= 0:
                try:
                    os.write(self.fd, struct.pack("<qqHHi", 0, 0, EV_FF, self.cur_id, 0))
                    fcntl.ioctl(self.fd, EVIOCRMFF, self.cur_id)
                except OSError:
                    pass
                self.cur_id = -1

    def play(self, duration_ms, magnitude):
        raw_dur = int(duration_ms)
        if raw_dur <= 60:
            # Ultra-short, crisp, light tap (~4ms high-freq pulse @ ~16% HW gain)
            gain = 0x2800
            duration_ms = 4
            period_ms = 4
            mag = max(0x0500, min(0x0B00, int(magnitude) // 6))
        else:
            # Gentle, non-boomy notification tap (~28% HW gain, capped duration)
            gain = 0x4800
            duration_ms = max(18, min(raw_dur // 2, 120))
            period_ms = 5
            mag = max(0x0A00, min(0x1800, int(magnitude) // 4))

        with self.lock:
            self._set_gain(gain)
            if self.cur_id >= 0:
                try:
                    os.write(self.fd, struct.pack("<qqHHi", 0, 0, EV_FF, self.cur_id, 0))
                    fcntl.ioctl(self.fd, EVIOCRMFF, self.cur_id)
                except OSError:
                    pass
                self.cur_id = -1
            buf = bytearray(48)
            struct.pack_into("<HhHHHHH", buf, 0, FF_PERIODIC, -1, 0, 0, 0, duration_ms, 0)
            struct.pack_into("<HHhhH", buf, 16, FF_SINE, period_ms, mag, 0, 0)
            try:
                fcntl.ioctl(self.fd, EVIOCSFF, buf, True)
                eff_id = struct.unpack_from("<h", buf, 2)[0]
                self.cur_id = eff_id
                os.write(self.fd, struct.pack("<qqHHi", 0, 0, EV_FF, eff_id, 1))
            except OSError as e:
                print(f"cs40l26 play error: {e}", file=sys.stderr, flush=True)

    def close(self):
        self.stop()
        try:
            os.close(self.fd)
        except OSError:
            pass


def ensure_bridge_devnode():
    for _ in range(20):
        for np in sorted(glob.glob("/sys/class/input/event*/device/name")):
            try:
                if open(np).read().strip() == "mustang-vibra-bridge":
                    ev = np.split("/")[4]
                    devp = f"/dev/input/{ev}"
                    if not os.path.exists(devp):
                        maj, mn = map(int, open(f"/sys/class/input/{ev}/dev").read().strip().split(":"))
                        os.mknod(devp, 0o666 | 0o020000, os.makedev(maj, mn))
                    return devp
            except OSError:
                pass
        time.sleep(0.05)
    return None


def main():
    signal.signal(signal.SIGINT, on_sig)
    signal.signal(signal.SIGTERM, on_sig)

    cs_dev = find_cs40l26()
    if not cs_dev:
        print("cs40l26_input not found", file=sys.stderr)
        return 1

    player = Cs40l26Player(cs_dev)
    ufd = os.open("/dev/uinput", os.O_RDWR)
    effects = {}

    try:
        fcntl.ioctl(ufd, UI_SET_EVBIT, EV_FF)
        fcntl.ioctl(ufd, UI_SET_FFBIT, FF_RUMBLE)
        fcntl.ioctl(ufd, UI_SET_FFBIT, FF_PERIODIC)
        fcntl.ioctl(ufd, UI_SET_FFBIT, FF_SINE)
        fcntl.ioctl(ufd, UI_SET_FFBIT, FF_GAIN)
        setup = struct.pack("<HHHH80sI", 0x06, 0x18D1, 0x4026, 1, b"mustang-vibra-bridge", 16)
        fcntl.ioctl(ufd, UI_DEV_SETUP, setup)
        fcntl.ioctl(ufd, UI_DEV_CREATE)
        devp = ensure_bridge_devnode()
        print(f"mustang-haptics-bridge v2 (light/crisp): ready ({devp} -> {cs_dev})", flush=True)

        ev_fmt = "<qqHHi"
        ev_size = struct.calcsize(ev_fmt)
        while running:
            r, _, _ = select.select([ufd], [], [], 0.5)
            if not r:
                continue
            try:
                data = os.read(ufd, ev_size)
            except InterruptedError:
                continue
            except OSError as e:
                if e.errno == errno.EINTR:
                    continue
                break
            if not data or len(data) < ev_size:
                break
            _, _, ev_type, code, value = struct.unpack(ev_fmt, data)
            if ev_type == EV_UINPUT and code == UI_FF_UPLOAD:
                buf = bytearray(104)
                struct.pack_into("<I", buf, 0, value)
                fcntl.ioctl(ufd, UI_BEGIN_FF_UPLOAD, buf, True)
                eff_type, eff_id = struct.unpack_from("<Hh", buf, 8)
                replay_len, _ = struct.unpack_from("<HH", buf, 8 + 10)
                if eff_type == FF_PERIODIC:
                    _, _, per_mag = struct.unpack_from("<HHh", buf, 8 + 16)
                    mag = abs(per_mag) or 0x4000
                else:
                    strong, weak = struct.unpack_from("<HH", buf, 8 + 16)
                    mag = max(strong, weak, 0x6000) // 2
                effects[eff_id] = (replay_len or 50, mag)
                struct.pack_into("<i", buf, 4, 0)
                fcntl.ioctl(ufd, UI_END_FF_UPLOAD, buf)
            elif ev_type == EV_UINPUT and code == UI_FF_ERASE:
                buf = bytearray(12)
                struct.pack_into("<I", buf, 0, value)
                fcntl.ioctl(ufd, UI_BEGIN_FF_ERASE, buf, True)
                eff_id = struct.unpack_from("<I", buf, 8)[0]
                effects.pop(eff_id, None)
                struct.pack_into("<i", buf, 4, 0)
                fcntl.ioctl(ufd, UI_END_FF_ERASE, buf)
            elif ev_type == EV_FF:
                if code == FF_GAIN:
                    continue
                if value > 0:
                    dur, mag = effects.get(code, (50, 0x4000))
                    player.play(dur, mag)
                else:
                    player.stop()
    finally:
        try:
            fcntl.ioctl(ufd, UI_DEV_DESTROY)
        except OSError:
            pass
        os.close(ufd)
        player.close()
    return 0


if __name__ == "__main__":
    sys.exit(main())
