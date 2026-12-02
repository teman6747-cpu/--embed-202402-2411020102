#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
串口校时 固件侧联调小工具（不经上位机，直接对串口发帧）

用途：烧录后先用串口助手或本工具确认「下行校时 + 文本应答」是否正常，
      再跑 pc_gateway.py 做网页与手机部分。

用法：
    python pc_set_time.py --port COM5              # 0xFF 探测 + 用本机时间校时
    python pc_set_time.py --port COM5 --invalid    # 发非法日期（月=13），验证 T6
    python pc_set_time.py --port COM5 --raw        # 只发 7 字节，不做探测

协议：下行 7 字节 = 年(后两位) 月 日 星期 时 分 秒，星期 1..7 = 周一..周日
      上行文本：ACK,<n> / TIME,OK / TIME,INVALID
"""
import argparse
import sys
import time
from datetime import datetime

try:
    import serial
except ImportError:
    print("缺少 pyserial，请先执行: python -m pip install pyserial")
    sys.exit(1)


def read_line(ser, timeout=2.0):
    deadline = time.time() + timeout
    buf = b""
    while time.time() < deadline:
        ch = ser.read(1)
        if not ch:
            continue
        buf += ch
        if ch == b"\n":
            return buf.decode("ascii", "replace").strip()
    return buf.decode("ascii", "replace").strip() or None


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--port", required=True, help="串口号，如 COM5")
    ap.add_argument("--baud", type=int, default=115200)
    ap.add_argument("--invalid", action="store_true", help="发送非法日期（月=13），预期 TIME,INVALID")
    ap.add_argument("--raw", action="store_true", help="跳过 0xFF 探测，直接发 7 字节")
    ap.add_argument("--dry-run", action="store_true", help="只打印要发送的字节")
    args = ap.parse_args()

    now = datetime.now()
    if args.invalid:
        frame = bytes([now.year % 100, 13, now.day, now.isoweekday(),
                       now.hour, now.minute, now.second])
    else:
        frame = bytes([now.year % 100, now.month, now.day, now.isoweekday(),
                       now.hour, now.minute, now.second])

    print(f"待发送: {frame.hex(' ')}  ({now:%Y-%m-%d %H:%M:%S} 星期{now.isoweekday()})")
    if args.dry_run:
        return 0

    with serial.Serial(args.port, args.baud, timeout=0.2) as ser:
        if not args.raw:
            ser.write(b"\xff")
            ser.flush()
            ack = read_line(ser, 1.5)
            print(f"0xFF 探测 -> {ack}")
            if not ack or not ack.startswith("ACK,"):
                print("[FAIL] 没有收到 ACK 文本，检查波特率/接线/是否还在跑旧固件")
                return 1
        ser.write(frame)
        ser.flush()
        res = read_line(ser, 2.0)
        print(f"校时应答 -> {res}")
        ok = (res == "TIME,OK" and not args.invalid) or (res == "TIME,INVALID" and args.invalid)
        print("[PASS]" if ok else "[FAIL]")
        return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main() or 0)
