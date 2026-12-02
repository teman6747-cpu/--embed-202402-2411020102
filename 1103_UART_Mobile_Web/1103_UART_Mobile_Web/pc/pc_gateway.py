#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
上位机网关：串口 -> 内存缓存 -> HTTP -> 手机网页

数据流（与《实验要求》《时序图——简版》一致）
    STM32 --USART1/USB--> 本程序 --HTTP 8765--> 电脑浏览器 / 手机浏览器

设计约束
  1) 网页每秒 GET /api/data 只读内存缓存，任何时候都不会去打开串口或重新采样；
  2) 串口线程与 HTTP 线程完全分离，拔掉 USB 只影响 connected 字段，不影响服务；
  3) 校时 POST /api/sync 立即返回 202（仅表示排队），真正结果靠后续 /api/data 里的
     sync.ok / sync.message 反映 —— 202 不等于校时成功；
  4) 7 秒内没有新的有效样本即判过期（stale），断开或过期时网页绝不显示"正常"。

端口约定（本实现定义，报告中同步说明）
  8765  主服务：网页 + /api/*
  9000  调试端口：同一份数据的只读镜像，用于排错时旁路观察，禁止校时（403）
  8766  备用端口：8765 被占用时自动回退监听，其余行为与主服务一致

用法
  python pc_gateway.py --port COM5
  python pc_gateway.py --port auto --open          # 自动找串口并打开浏览器
  python pc_gateway.py --sim                       # 仅调试网页用，禁止作为验收证据
"""

import argparse
import json
import os
import queue
import re
import socket
import sys
import threading
import time
from collections import deque
from datetime import datetime
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

try:
    import serial
    from serial.tools import list_ports
except ImportError:  # pragma: no cover
    serial = None
    list_ports = None

BASE_DIR = os.path.dirname(os.path.abspath(__file__))
WEB_DIR = os.path.join(BASE_DIR, "web")
HISTORY_MAX = 180
STALE_SECONDS = 7.0

STATUS_TEXT = {
    0: "采集正常",
    1: "传感器超时",
    2: "脉宽越界",
    3: "校验错误",
}

LINE_ENV = re.compile(
    r"^ENV,(\d+),(-?\d+),(\d+),(\d+),(\d{2}):(\d{2}):(\d{2})$"
)
LINE_ERR = re.compile(r"^ERR,(\d+),(\d+)$")
LINE_ACK = re.compile(r"^ACK,(\d+)$")
LINE_TIME = re.compile(r"^TIME,(OK|INVALID)$")


class State:
    """线程共享状态，所有读写都在 lock 内完成。"""

    def __init__(self):
        self.lock = threading.Lock()
        self.port = None
        self.connected = False
        self.temperature = None
        self.humidity = None
        self.seq = None
        self.sensor_status = None
        self.device_time = None
        self.recv_ts = None          # 电脑收到"最新有效样本"的本地时间（time.time()）
        self.last_valid_ts = None    # 最近一次有效样本时间，7 秒过期以此为准
        self.last_line_ts = None     # 最近一次收到任何报文的时间（含 ERR/ACK）
        self.last_err = None
        self.history = deque(maxlen=HISTORY_MAX)
        self.counters = {"env": 0, "err": 0, "ack": 0, "time_ok": 0,
                         "time_invalid": 0, "bytes_lines": 0}
        self.sync = {
            "pending": False,
            "ok": None,
            "message": "尚未校时",
            "at": None,
            "ticket": 0,
            "history": [],
        }
        self.server_info = {}

    def snapshot(self):
        now = time.time()
        with self.lock:
            age = None if self.last_valid_ts is None else max(0.0, now - self.last_valid_ts)
            stale = (age is None) or (age > STALE_SECONDS)
            hist = list(self.history)
            temps = [h["t"] for h in hist if h["t"] is not None]
            humis = [h["h"] for h in hist if h["h"] is not None]
            data = {
                "connected": self.connected,
                "port": self.port,
                "temperature": self.temperature,
                "humidity": self.humidity,
                "seq": self.seq,
                "device_time": self.device_time,
                "recv_time": (datetime.fromtimestamp(self.recv_ts).strftime("%H:%M:%S")
                              if self.recv_ts else None),
                "age_s": None if age is None else round(age, 1),
                "stale": stale,
                "sensor_status": self.sensor_status,
                "sensor_status_text": STATUS_TEXT.get(self.sensor_status, "无数据")
                if self.sensor_status is not None else "无数据",
                "last_err": self.last_err,
                "minmax": {
                    "t_min": min(temps) if temps else None,
                    "t_max": max(temps) if temps else None,
                    "h_min": min(humis) if humis else None,
                    "h_max": max(humis) if humis else None,
                },
                "history": hist,
                "sync": self.sync,
                "counters": self.counters,
                "server": self.server_info,
                "server_time": datetime.now().strftime("%H:%M:%S"),
            }
        return data


class Gateway:
    def __init__(self, args):
        self.args = args
        self.state = State()
        self.events = queue.Queue()
        self.ser = None
        self.ser_lock = threading.Lock()
        self.sync_lock = threading.Lock()
        self.stop_flag = threading.Event()

    # ---------------- 串口 ----------------
    def open_serial(self):
        if serial is None:
            print("[FATAL] 未安装 pyserial，请先执行: pip install pyserial", flush=True)
            return False
        port = self.args.port
        if port == "auto":
            port = self.auto_port()
            if not port:
                return False
        try:
            if "://" in port:
                # 开发自测：socket:// 或 loop:// 等 pyserial URL，便于无硬件时跑通协议
                self.ser = serial.serial_for_url(port, baudrate=self.args.baud, timeout=0.2)
            else:
                self.ser = serial.Serial(port, self.args.baud, timeout=0.2)
            with self.state.lock:
                self.state.port = port
                self.state.connected = True
            print(f"[INFO] 串口已打开 {port} @ {self.args.baud}", flush=True)
            return True
        except Exception as exc:                      # noqa: BLE001
            with self.state.lock:
                self.state.connected = False
            print(f"[WARN] 打开串口 {port} 失败: {exc}", flush=True)
            return False

    def auto_port(self):
        ports = list(list_ports.comports()) if list_ports else []
        for p in ports:
            desc = f"{p.description} {p.manufacturer or ''}"
            if any(k in desc.lower() for k in ("usb", "serial", "ch340", "cp210", "stlink")):
                return p.device
        if ports:
            return ports[0].device
        return None

    def serial_worker(self):
        while not self.stop_flag.is_set():
            if self.ser is None:
                if not self.open_serial():
                    time.sleep(2.0)
                    continue
            try:
                raw = self.ser.readline()
            except Exception as exc:                  # noqa: BLE001
                print(f"[WARN] 串口读异常，准备重连: {exc}", flush=True)
                self.close_serial()
                continue
            if not raw:
                continue
            try:
                text = raw.decode("ascii", "replace").strip()
            except Exception:                         # noqa: BLE001
                continue
            if text:
                self.handle_line(text)

    def close_serial(self):
        with self.ser_lock:
            try:
                if self.ser:
                    self.ser.close()
            except Exception:                         # noqa: BLE001
                pass
            self.ser = None
        with self.state.lock:
            self.state.connected = False

    def write_bytes(self, payload):
        with self.ser_lock:
            if self.ser is None:
                raise RuntimeError("串口未连接")
            self.ser.write(payload)
            self.ser.flush()

    # ---------------- 报文解析 ----------------
    def handle_line(self, text):
        now = time.time()
        with self.state.lock:
            self.state.counters["bytes_lines"] += 1
            self.state.last_line_ts = now
        self.events.put(text)

        m = LINE_ENV.match(text)
        if m:
            seq = int(m.group(1))
            temp = int(m.group(2)) / 10.0
            humi = int(m.group(3)) / 10.0
            status = int(m.group(4))
            dev_time = f"{m.group(5)}:{m.group(6)}:{m.group(7)}"
            with self.state.lock:
                self.state.counters["env"] += 1
                self.state.seq = seq
                self.state.device_time = dev_time
                self.state.sensor_status = status
                if status == 0:
                    # 只有采集正常才更新温湿度、接收时间与趋势；失败时全部保留旧值，
                    # 这样"超过 7 秒没有有效样本"才真的会过期，而不是被 ERR 续命
                    self.state.temperature = temp
                    self.state.humidity = humi
                    self.state.last_err = None
                    self.state.recv_ts = now
                    self.state.last_valid_ts = now
                    self.state.history.append({
                        "ts": datetime.fromtimestamp(now).strftime("%H:%M:%S"),
                        "t": temp, "h": humi,
                    })
                else:
                    self.state.last_err = f"传感器状态 {status}（{STATUS_TEXT.get(status, '未知')}）"
            return

        m = LINE_ERR.match(text)
        if m:
            with self.state.lock:
                self.state.counters["err"] += 1
                self.state.sensor_status = int(m.group(1))
                self.state.last_err = (f"ERR {m.group(1)} "
                                       f"({STATUS_TEXT.get(int(m.group(1)), '未知')}) "
                                       f"连续 {m.group(2)} 次")
            return

        m = LINE_TIME.match(text)
        if m:
            with self.state.lock:
                if m.group(1) == "OK":
                    self.state.counters["time_ok"] += 1
                else:
                    self.state.counters["time_invalid"] += 1
            return

        m = LINE_ACK.match(text)
        if m:
            with self.state.lock:
                self.state.counters["ack"] += 1

    # ---------------- 校时 ----------------
    def wait_for(self, predicate, timeout):
        """在事件队列里等一条满足条件的报文，ENV/ERR 之类直接跳过。"""
        deadline = time.time() + timeout
        while time.time() < deadline:
            try:
                text = self.events.get(timeout=0.1)
            except queue.Empty:
                continue
            if predicate(text):
                return text
        return None

    def sync_worker(self, ticket):
        dt = datetime.now()
        steps = []
        result = {"ok": False, "message": "", "at": dt.strftime("%H:%M:%S"),
                  "ticket": ticket, "steps": steps}
        try:
            with self.ser_lock:
                if self.ser is None:
                    raise RuntimeError("串口未连接")
            # 1) 0xFF 探测：要求开发板丢弃半包、重建组包边界
            self.drain_events()
            self.write_bytes(b"\xff")
            ack = self.wait_for(lambda s: s.startswith("ACK,"), 1.5)
            steps.append({"step": "0xFF 探测", "expect": "ACK,<n>", "got": ack or "无应答",
                          "pass": ack is not None})
            if ack is None:
                raise RuntimeError("0xFF 探测无 ACK 应答，检查串口线与 COM 口")

            # 2) 故意发 7 字节非法日期（月=0），确认开发板整组拒绝且不破坏原时钟
            self.write_bytes(bytes([0, 0, 0, 0, 0, 0, 0]))
            probe = self.wait_for(lambda s: s.startswith("TIME,"), 1.5)
            steps.append({"step": "非法包探测", "expect": "TIME,INVALID",
                          "got": probe or "无应答", "pass": probe == "TIME,INVALID"})
            if probe != "TIME,INVALID":
                raise RuntimeError("开发板未拒绝非法日期，拒绝校时以免污染时钟")

            # 3) 发送真正的七字节电脑本地日期时间
            payload = bytes([dt.year % 100, dt.month, dt.day,
                             dt.isoweekday(), dt.hour, dt.minute, dt.second])
            self.write_bytes(payload)
            got = self.wait_for(lambda s: s.startswith("TIME,"), 2.0)
            steps.append({"step": f"下发 {payload.hex(' ')}", "expect": "TIME,OK",
                          "got": got or "无应答", "pass": got == "TIME,OK"})
            if got != "TIME,OK":
                raise RuntimeError(f"开发板返回 {got or '无应答'}")

            result["ok"] = True
            result["message"] = (f"开发板已确认校时成功：{dt.strftime('%Y-%m-%d %H:%M:%S')}")
        except Exception as exc:                      # noqa: BLE001
            result["ok"] = False
            result["message"] = f"校时失败：{exc}"
        finally:
            with self.state.lock:
                prev = self.state.sync.get("history", [])
                prev.insert(0, {"ok": result["ok"], "at": result["at"],
                                "message": result["message"]})
                result["history"] = prev[:5]
                result["pending"] = False
                self.state.sync = result
            print(f"[SYNC] {result['message']}", flush=True)

    def drain_events(self):
        while True:
            try:
                self.events.get_nowait()
            except queue.Empty:
                return

    def request_sync(self):
        with self.sync_lock:
            with self.state.lock:
                if self.state.sync.get("pending"):
                    return self.state.sync.get("ticket")
                self.state.sync["pending"] = True
                ticket = self.state.sync.get("ticket", 0) + 1
                self.state.sync["ticket"] = ticket
                self.state.sync["message"] = "已排队，等待开发板确认"
            t = threading.Thread(target=self.sync_worker, args=(ticket,), daemon=True)
            t.start()
            return ticket

    # ---------------- 模拟模式（仅供网页调试） ----------------
    def sim_worker(self):
        seq = 1480
        t0 = 20.6
        h0 = 62.0
        while not self.stop_flag.is_set():
            seq += 1
            t0 += (0.12 if seq % 40 < 20 else -0.09) + (0.02 if seq % 7 == 0 else 0.0)
            h0 += (0.4 if seq % 33 < 16 else -0.3)
            now = time.time()
            with self.state.lock:
                self.state.connected = True
                self.state.port = "SIMULATED"
                self.state.seq = seq
                self.state.temperature = round(t0, 1)
                self.state.humidity = round(h0, 1)
                self.state.sensor_status = 0
                self.state.device_time = datetime.now().strftime("%H:%M:%S")
                self.state.recv_ts = now
                self.state.last_valid_ts = now
                self.state.counters["env"] += 1
                self.state.history.append({
                    "ts": datetime.fromtimestamp(now).strftime("%H:%M:%S"),
                    "t": self.state.temperature, "h": self.state.humidity})
            time.sleep(2.1)


# ---------------- HTTP ----------------
class Handler(BaseHTTPRequestHandler):
    gateway = None
    read_only = False

    def log_message(self, fmt, *args):               # 静音默认访问日志
        pass

    def _send(self, code, body, ctype="application/json; charset=utf-8"):
        if isinstance(body, str):
            body = body.encode("utf-8")
        self.send_response(code)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(body)))
        self.send_header("Cache-Control", "no-store")
        self.end_headers()
        self.wfile.write(body)

    def _json(self, obj, code=200):
        self._send(code, json.dumps(obj, ensure_ascii=False))

    def do_GET(self):                                # noqa: N802
        path = self.path.split("?")[0]
        if path in ("/", "/index.html"):
            fp = os.path.join(WEB_DIR, "index.html")
            if not os.path.exists(fp):
                return self._send(404, "index.html 缺失", "text/plain; charset=utf-8")
            with open(fp, "rb") as f:
                return self._send(200, f.read(), "text/html; charset=utf-8")
        if path == "/api/data":
            return self._json(self.gateway.state.snapshot())
        if path == "/api/health":
            return self._json({"ok": True, "read_only": self.read_only})
        return self._send(404, "not found", "text/plain; charset=utf-8")

    def do_POST(self):                               # noqa: N802
        path = self.path.split("?")[0]
        if path == "/api/sync":
            if self.read_only:
                return self._json({"error": "只读端口不允许校时"}, 403)
            ticket = self.gateway.request_sync()
            return self._json({"queued": True, "ticket": ticket,
                               "note": "202 只表示排队，结果请轮询 /api/data 的 sync 字段"}, 202)
        return self._send(404, "not found", "text/plain; charset=utf-8")


def serve(port, gateway, read_only=False, fallback=None):
    handler = type("BoundHandler", (Handler,), {"gateway": gateway, "read_only": read_only})
    try:
        httpd = ThreadingHTTPServer(("0.0.0.0", port), handler)
    except OSError as exc:
        if fallback:
            print(f"[WARN] 端口 {port} 不可用（{exc}），改用备用端口 {fallback}", flush=True)
            return serve(fallback, gateway, read_only, None)
        raise
    print(f"[INFO] HTTP 监听 0.0.0.0:{port}{'（只读）' if read_only else ''}", flush=True)
    return httpd


def main():
    ap = argparse.ArgumentParser(description="串口上报与手机网页监测 上位机")
    ap.add_argument("--port", default="auto", help="串口号，如 COM5；auto 表示自动探测")
    ap.add_argument("--baud", type=int, default=115200)
    ap.add_argument("--http", type=int, default=8765, help="主端口，默认 8765")
    ap.add_argument("--fallback", type=int, default=8766, help="8765 被占用时的备用端口")
    ap.add_argument("--debug-port", type=int, default=9000, help="只读调试端口，0 表示关闭")
    ap.add_argument("--open", action="store_true", help="启动后打开默认浏览器")
    ap.add_argument("--sim", action="store_true", help="模拟数据，仅供网页调试，禁止作为验收证据")
    ap.add_argument("--config", default=os.path.join(BASE_DIR, "config.json"))

    # 先读配置文件作为默认值，命令行参数优先级更高
    cfg_path = os.path.join(BASE_DIR, "config.json")
    if "--config" in sys.argv:
        cfg_path = sys.argv[sys.argv.index("--config") + 1]
    if os.path.exists(cfg_path):
        try:
            with open(cfg_path, "r", encoding="utf-8") as f:
                cfg = json.load(f)
            ap.set_defaults(**cfg)
            print(f"[INFO] 已载入配置 {cfg_path}", flush=True)
        except Exception as exc:                      # noqa: BLE001
            print(f"[WARN] 读取配置失败，使用默认值: {exc}", flush=True)

    args = ap.parse_args()

    gw = Gateway(args)
    gw.state.server_info = {"http_port": args.http, "debug_port": args.debug_port,
                            "fallback_port": args.fallback, "baud": args.baud,
                            "mode": "SIM" if args.sim else "SERIAL"}

    if args.sim:
        print("[WARN] 模拟模式：数据为生成值，只能用于调试界面，不能作为验收证据", flush=True)
        threading.Thread(target=gw.sim_worker, daemon=True).start()
    else:
        threading.Thread(target=gw.serial_worker, daemon=True).start()

    main_srv = serve(args.http, gw, read_only=False, fallback=args.fallback)
    gw.state.server_info["http_port"] = main_srv.server_address[1]
    servers = [main_srv]

    if args.debug_port:
        try:
            servers.append(serve(args.debug_port, gw, read_only=True))
        except OSError as exc:
            print(f"[WARN] 调试端口 {args.debug_port} 启动失败: {exc}", flush=True)

    for srv in servers[1:]:
        threading.Thread(target=srv.serve_forever, daemon=True).start()

    url = f"http://127.0.0.1:{main_srv.server_address[1]}/"
    print(f"[INFO] 电脑本机访问 {url}", flush=True)
    for ip in local_ips():
        print(f"[INFO] 手机访问     http://{ip}:{main_srv.server_address[1]}/", flush=True)
    print("[INFO] Ctrl+C 结束服务", flush=True)

    if args.open:
        try:
            import webbrowser
            webbrowser.open(url)
        except Exception:                             # noqa: BLE001
            pass

    try:
        main_srv.serve_forever()
    except KeyboardInterrupt:
        print("\n[INFO] 正在退出", flush=True)
    finally:
        gw.stop_flag.set()
        gw.close_serial()


def local_ips():
    """列出本机可被手机访问的 IPv4 地址。

    依次尝试：UDP 路由探测（最准）→ ipconfig 解析（备用，不依赖第三方库）
    → 主机名解析。过滤 127/169.254 与 IPv6，避免把虚拟网卡或历史地址当成主地址。
    """
    ips = []

    def push(ip):
        if not ip or ip.startswith("127.") or ip.startswith("169.254."):
            return
        if ip.count(".") != 3 or ip in ips:
            return
        ips.append(ip)

    # 1) UDP 路由探测：拿到默认出口网卡的地址
    try:
        s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        s.settimeout(0.3)
        s.connect(("8.8.8.8", 80))
        push(s.getsockname()[0])
        s.close()
    except Exception:                                 # noqa: BLE001
        pass

    # 2) ipconfig 解析：即便没有默认路由也能列出所有 IPv4
    if not ips:
        try:
            import subprocess
            out = subprocess.run(["ipconfig"], capture_output=True, timeout=6)
            text = out.stdout.decode("gbk", "ignore")
            found = re.findall(r"\b(\d{1,3}(?:\.\d{1,3}){3})\b", text)
            # 私网地址优先（手机热点 / 局域网），其次才是其它
            for ip in found:
                if ip.startswith(("192.168.", "10.", "172.")):
                    push(ip)
        except Exception:                             # noqa: BLE001
            pass

    # 3) 主机名解析兜底
    try:
        for info in socket.getaddrinfo(socket.gethostname(), None):
            if info[4][0].count(".") == 3:
                push(info[4][0])
    except Exception:                                 # noqa: BLE001
        pass

    return ips[:2] or ["127.0.0.1"]


if __name__ == "__main__":
    main()
