#!/usr/bin/env python3
"""BusOTA W5 OTA 上位机（支持单节点与双节点批次）。

职责：
  - 读取节点应用 .bin，校验长度（1..24KB），计算 CRC-16/CCITT-FALSE
  - 按串口行协议向网关发送（node=A / B / AB，AB 为一次上传依次升级 A、B）：
      OTA_BEGIN node=<A|B|AB> size=<n> crc=0x<XXXX> ver=<major>.<minor>.<patch>
      OTA_DATA seq=<n> hex=<最多128字节十六进制>
      OTA_END
      OTA_ABORT（失败时）
  - 读取网关日志中的 [OTA] 行显示进度/错误，DATA 行按 1s 超时重发最多 3 次
  - 最终以网关批次级 [OTA] DONE ok 为准（此前已逐节点完成重启版本校验）
  - 支持断链续传：显示 WAIT_LINK/RESUME；等待 DONE 超时不会自动发 OTA_ABORT
  - --dry-run 只校验镜像并打印 size/CRC16/分块数，不打开串口
"""

import argparse
import re
import sys
import time
from pathlib import Path

MAX_IMAGE_SIZE = 24 * 1024
DATA_CHUNK_SIZE = 128
DEFAULT_ACK_TIMEOUT = 1.0
DEFAULT_FINAL_TIMEOUT = 0.0  # 0 表示一直等待批次 DONE（断链续传期间不超时退出）
DEFAULT_RETRIES = 3

RE_BEGIN_OK = re.compile(r"\[OTA\] BEGIN ok\b")
RE_DATA_OK = re.compile(r"\[OTA\] DATA seq=(\d+) ok\b")
RE_END_OK = re.compile(r"\[OTA\] END ok\b")
RE_DONE_OK = re.compile(r"\[OTA\] DONE ok\b")
RE_NODE_PROGRESS = re.compile(r"\[OTA\] progress node=([AB]) (\d+)/(\d+)\b")
RE_NODE_DONE = re.compile(
    r"\[OTA\] NODE ([AB]) DONE ok ver=v(\d+\.\d+\.\d+)\b"
)
RE_WAIT_LINK = re.compile(r"\[OTA\] WAIT_LINK node=([AB])\b")
RE_RESUME_SEQ = re.compile(
    r"\[OTA\] RESUME node=([AB]) next_seq=(\d+)/(\d+)\b"
)
RE_RESUME_OK = re.compile(r"\[OTA\] RESUME node=([AB]) target=ok\b")
RE_OTA_ERROR = re.compile(
    r"\[OTA\] (ERR\b|TX err\b|(BEGIN|DATA|END|DONE)\b.*\berr\b)"
)


class OtaError(Exception):
    """OTA 工具可预期错误。"""


def crc16_ccitt(data: bytes) -> int:
    """CRC-16/CCITT-FALSE，与 firmware/common/Src/crc16.c、meta_tool.py 一致。"""
    crc = 0xFFFF
    for byte in data:
        crc ^= byte << 8
        for _ in range(8):
            if crc & 0x8000:
                crc = ((crc << 1) ^ 0x1021) & 0xFFFF
            else:
                crc = (crc << 1) & 0xFFFF
    return crc


def parse_version(text: str):
    parts = text.split(".")
    if len(parts) != 3:
        raise argparse.ArgumentTypeError("版本格式必须是 major.minor.patch，例如 0.3.0")
    try:
        nums = tuple(int(p, 10) for p in parts)
    except ValueError:
        raise argparse.ArgumentTypeError("版本号必须是十进制数字")
    if any(n < 0 or n > 255 for n in nums):
        raise argparse.ArgumentTypeError("版本号每段必须在 0..255 之间")
    return nums


def parse_node(text: str) -> str:
    node = text.strip().upper()
    if node not in ("A", "B", "AB"):
        raise argparse.ArgumentTypeError("节点只能是 A、B 或 AB")
    return node


def version_text(version) -> str:
    return f"{version[0]}.{version[1]}.{version[2]}"


def load_image(path: Path) -> bytes:
    try:
        image = path.read_bytes()
    except OSError as exc:
        raise ValueError(f"无法读取镜像 {path}: {exc}") from exc
    if len(image) == 0:
        raise ValueError("镜像为空")
    if len(image) > MAX_IMAGE_SIZE:
        raise ValueError(f"镜像大小 {len(image)} 超过分区上限 {MAX_IMAGE_SIZE}")
    return image


def build_begin_line(node: str, size: int, crc: int, version) -> str:
    return (
        f"OTA_BEGIN node={node} size={size} crc=0x{crc:04X} "
        f"ver={version_text(version)}\n"
    )


def build_data_line(seq: int, chunk: bytes) -> str:
    return f"OTA_DATA seq={seq} hex={chunk.hex().upper()}\n"


def iter_chunks(image: bytes, chunk_size: int = DATA_CHUNK_SIZE):
    for seq, offset in enumerate(range(0, len(image), chunk_size)):
        yield seq, image[offset:offset + chunk_size]


def chunk_count(size: int, chunk_size: int = DATA_CHUNK_SIZE) -> int:
    return (size + chunk_size - 1) // chunk_size


class GatewayLink:
    """封装网关串口：发送命令、按行回显并等待 [OTA] 响应。"""

    def __init__(self, port, baud: int, echo: bool = True):
        try:
            import serial  # pyserial，仅在真正串口发送时导入
        except ImportError as exc:
            raise OtaError("缺少 pyserial，请先执行: pip install pyserial") from exc
        try:
            self._serial = serial.Serial(
                port=port,
                baudrate=baud,
                timeout=0.05,
                write_timeout=1.0,
            )
        except Exception as exc:  # serial.SerialException 等
            raise OtaError(f"打开串口 {port} 失败: {exc}") from exc
        self._buf = b""
        self.echo = echo

    def close(self) -> None:
        try:
            self._serial.close()
        except Exception:
            pass

    def write_line(self, line: str) -> None:
        try:
            self._serial.write(line.encode("ascii"))
            self._serial.flush()
        except Exception as exc:
            raise OtaError(f"串口写入失败: {exc}") from exc

    def wait_for(self, matcher, timeout: float, desc: str):
        """读取行直到 matcher(line) 返回真值；超时抛 TimeoutError，网关报错抛 OtaError。
        timeout <= 0 表示无限等待，用于断链续传期间等待最终 DONE。"""
        deadline = None if timeout <= 0 else time.monotonic() + timeout
        while True:
            while b"\n" in self._buf:
                raw, self._buf = self._buf.split(b"\n", 1)
                line = raw.decode("ascii", errors="replace").strip()
                if not line:
                    continue
                if self.echo:
                    progress = RE_NODE_PROGRESS.search(line)
                    node_done = RE_NODE_DONE.search(line)
                    wait_link = RE_WAIT_LINK.search(line)
                    resume_seq = RE_RESUME_SEQ.search(line)
                    resume_ok = RE_RESUME_OK.search(line)
                    if progress is not None:
                        base = int(progress.group(2))
                        total = max(1, int(progress.group(3)))
                        print(
                            f"OTA: CAN node={progress.group(1)} "
                            f"{base}/{total} ({base * 100 // total}%)",
                            flush=True,
                        )
                    elif node_done is not None:
                        print(
                            f"OTA: 节点 {node_done.group(1)} 已校验 "
                            f"ver=v{node_done.group(2)}",
                            flush=True,
                        )
                    elif wait_link is not None:
                        print(
                            f"OTA: 节点 {wait_link.group(1)} 链路中断，等待恢复...",
                            flush=True,
                        )
                    elif resume_seq is not None:
                        print(
                            f"OTA: 节点 {resume_seq.group(1)} 从断点继续 "
                            f"seq={resume_seq.group(2)}/{resume_seq.group(3)}",
                            flush=True,
                        )
                    elif resume_ok is not None:
                        print(
                            f"OTA: 节点 {resume_ok.group(1)} 已确认目标版本",
                            flush=True,
                        )
                    else:
                        print(f"[GW] {line}", flush=True)
                if RE_OTA_ERROR.search(line):
                    raise OtaError(f"网关错误: {line}")
                result = matcher(line)
                if result:
                    return result
            if deadline is not None:
                remaining = deadline - time.monotonic()
                if remaining <= 0:
                    raise TimeoutError(desc)
                read_timeout = min(0.05, remaining)
            else:
                read_timeout = 0.05
            try:
                self._serial.timeout = read_timeout
                chunk = self._serial.read(256)
            except Exception as exc:
                raise OtaError(f"串口读取失败: {exc}") from exc
            if chunk:
                self._buf += chunk

    def wait_begin_ok(self, timeout: float):
        self.wait_for(
            lambda line: True if RE_BEGIN_OK.search(line) else None,
            timeout,
            "等待 OTA_BEGIN 确认超时",
        )

    def wait_data_ack(self, seq: int, timeout: float):
        def match(line):
            m = RE_DATA_OK.search(line)
            if m is not None and int(m.group(1)) == seq:
                return True
            return None

        self.wait_for(match, timeout, f"等待 OTA_DATA seq={seq} 确认超时")

    def wait_end_ok(self, timeout: float):
        self.wait_for(
            lambda line: True if RE_END_OK.search(line) else None,
            timeout,
            "等待 OTA_END 确认超时",
        )

    def wait_done_ok(self, timeout: float):
        self.wait_for(
            lambda line: True if RE_DONE_OK.search(line) else None,
            timeout,
            "等待 OTA DONE 超时",
        )


def upload(link: GatewayLink, node: str, image: bytes, version,
           ack_timeout: float, final_timeout: float, retries: int) -> None:
    size = len(image)
    crc = crc16_ccitt(image)
    total = chunk_count(size)
    step = max(1, total // 10)
    accepted = False
    ended = False

    try:
        begin_line = build_begin_line(node, size, crc, version)
        link.write_line(begin_line)
        link.wait_begin_ok(ack_timeout)
        accepted = True

        for seq, chunk in iter_chunks(image):
            line = build_data_line(seq, chunk)
            for attempt in range(1, retries + 1):
                link.write_line(line)
                try:
                    link.wait_data_ack(seq, ack_timeout)
                    break
                except TimeoutError:
                    if attempt >= retries:
                        raise TimeoutError(
                            f"OTA_DATA seq={seq} 等待确认超时（已重试 {retries} 次）"
                        )
                    print(
                        f"OTA: DATA seq={seq} 等待确认超时，重发 {attempt}/{retries}",
                        flush=True,
                    )
            done = seq + 1
            if done == total or done % step == 0:
                print(
                    f"OTA: 串口发送 {done}/{total} ({done * 100 // total}%)",
                    flush=True,
                )

        link.write_line("OTA_END\n")
        link.wait_end_ok(ack_timeout)
        ended = True
        link.wait_done_ok(final_timeout)
        print(
            f"OTA: 完成 node={node} size={size} crc=0x{crc:04X} "
            f"ver={version_text(version)}",
            flush=True,
        )
    except (OtaError, TimeoutError) as exc:
        # 等待批次 DONE 期间允许断链等待；只有上传阶段失败才自动中止网关任务
        if accepted and not ended:
            try:
                link.write_line("OTA_ABORT\n")
            except OtaError:
                pass
        if isinstance(exc, TimeoutError):
            raise OtaError(str(exc)) from exc
        raise


def build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(
        description="BusOTA W5 OTA 上位机（串口行协议，支持单/双节点）"
    )
    parser.add_argument("image", type=Path, help="节点应用固件 .bin 路径")
    parser.add_argument(
        "--node", type=parse_node, default="A",
        help="目标节点 A/B/AB（默认 A）",
    )
    parser.add_argument(
        "--version", type=parse_version, default=(0, 2, 0),
        help="固件版本 major.minor.patch（默认 0.2.0）",
    )
    parser.add_argument("--port", help="网关串口，例如 COM5")
    parser.add_argument(
        "--baud", type=int, default=115200, help="串口波特率（默认 115200）"
    )
    parser.add_argument(
        "--dry-run", action="store_true",
        help="只校验镜像并打印 size/CRC16/分块数，不打开串口",
    )
    parser.add_argument(
        "--ack-timeout", type=float, default=DEFAULT_ACK_TIMEOUT,
        help=f"BEGIN/DATA/END 行确认超时秒数（默认 {DEFAULT_ACK_TIMEOUT}）",
    )
    parser.add_argument(
        "--final-timeout", type=float, default=DEFAULT_FINAL_TIMEOUT,
        help="等待网关最终 DONE 的超时秒数（默认 0=无限等待，断链期间不中止任务）",
    )
    parser.add_argument(
        "--retries", type=int, default=DEFAULT_RETRIES,
        help=f"OTA_DATA 超时重发次数（默认 {DEFAULT_RETRIES}）",
    )
    return parser


def main(argv=None) -> int:
    args = build_parser().parse_args(argv)

    try:
        image = load_image(args.image)
    except ValueError as exc:
        print(f"错误：{exc}", file=sys.stderr)
        return 1

    crc = crc16_ccitt(image)
    size = len(image)
    total = chunk_count(size)
    ver = version_text(args.version)

    if args.ack_timeout <= 0 or args.final_timeout < 0 or args.retries < 1:
        print("错误：--ack-timeout 必须大于 0，--final-timeout 不能为负，--retries 必须 >= 1",
              file=sys.stderr)
        return 1

    if args.dry_run:
        print(
            f"node={args.node} size={size} crc=0x{crc:04X} ver={ver} "
            f"chunks={total} chunk_size={DATA_CHUNK_SIZE}"
        )
        return 0

    if not args.port:
        print("错误：未指定 --port（或使用 --dry-run 仅检查镜像）", file=sys.stderr)
        return 1

    link = None
    try:
        link = GatewayLink(args.port, args.baud)
        upload(
            link,
            args.node,
            image,
            args.version,
            args.ack_timeout,
            args.final_timeout,
            args.retries,
        )
    except OtaError as exc:
        print(f"错误：{exc}", file=sys.stderr)
        return 1
    finally:
        if link is not None:
            link.close()
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
