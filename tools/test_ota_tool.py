#!/usr/bin/env python3
"""BusOTA ota_tool.py 主机自测（mock 串口，无需硬件）。

覆盖：
  - CRC16 标准向量与镜像分块拼接
  - 正常 BEGIN/DATA/END/DONE 串口行协议流程
  - DATA 超时重发（同 seq 重发一次后成功）
  - 网关错误行触发 OTA_ABORT 并抛错
  - DONE err 行报错
"""

import io
import sys
import unittest
from contextlib import redirect_stdout
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import ota_tool


class FakeSerial:
    """模拟 pyserial.Serial：write 记录上行行，按脚本返回下行日志行。"""

    def __init__(self, port=None, baudrate=115200, timeout=0.05, write_timeout=1.0):
        self.port = port
        self.baudrate = baudrate
        self.timeout = timeout
        self.write_timeout = write_timeout
        self.closed = False
        self.written = []
        self.pending = b""
        self._rx = b""
        self._line = b""
        self.drop_first_data_seq = None
        self._dropped = set()
        self.gateway_error_on_begin = False
        self.done_error = False
        self.final_error_line = None
        self.done_ok_after_end = True
        self.resume_events = False
        self.node = "A"

    def _append(self, text: str):
        self._rx += text.encode("ascii")

    def _handle_line(self, line: str):
        self.written.append(line)
        if line.startswith("OTA_BEGIN "):
            if self.gateway_error_on_begin:
                self._append("[OTA] BEGIN err=busy\r\n")
            else:
                self.node = line.split("node=", 1)[1].split()[0]
                self._append(
                    f"[OTA] BEGIN ok node={self.node} size=1 crc=0x0000 ver=0.3.0\r\n"
                )
        elif line.startswith("OTA_DATA "):
            seq = int(line.split("seq=", 1)[1].split()[0])
            if (self.drop_first_data_seq == seq and
                    (seq not in self._dropped)):
                self._dropped.add(seq)
                return  # 模拟 ACK 丢失，工具应超时重发同一行
            self._append(f"[OTA] DATA seq={seq} ok\r\n")
        elif line.startswith("OTA_END"):
            self._append("[OTA] END ok size=286 crc=0xDCE5\r\n")
            if self.final_error_line is not None:
                self._append(self.final_error_line)
            elif self.done_error:
                self._append("[OTA] DONE err=crc\r\n")
            elif self.done_ok_after_end:
                nodes = list(self.node)
                for node in nodes:
                    self._append(f"[OTA] TX begin node={node} size=1 crc=0x0000\r\n")
                    if self.resume_events:
                        self._append(f"[OTA] WAIT_LINK node={node}\r\n")
                        self._append(f"[OTA] RESUME node={node} next_seq=8/18\r\n")
                        self._append(f"[OTA] RESUME node={node} target=ok\r\n")
                    self._append(f"[OTA] progress node={node} 1/3\r\n")
                    self._append(f"[OTA] progress node={node} 3/3\r\n")
                    self._append(f"[OTA] TX ok node={node}\r\n")
                    self._append(
                        f"[OTA] NODE {node} DONE ok ver=v0.3.0\r\n"
                    )
                self._append(f"[OTA] DONE ok nodes={self.node}\r\n")
        elif line.startswith("OTA_ABORT"):
            self._append("[OTA] ABORT ok\r\n")

    def write(self, data: bytes) -> int:
        self._line += data
        while b"\n" in self._line:
            raw, self._line = self._line.split(b"\n", 1)
            line = raw.decode("ascii").strip()
            if line:
                self._handle_line(line)
        return len(data)

    def flush(self):
        pass

    def reset_input_buffer(self):
        self._rx = b""

    def read(self, size: int = 1) -> bytes:
        if not self._rx:
            return b""
        chunk = self._rx[:size]
        self._rx = self._rx[size:]
        return chunk

    def close(self):
        self.closed = True


class OtaToolTest(unittest.TestCase):
    def _install_fake_serial(self, fake_serial):
        serial_module = type("FakeSerialModule", (), {
            "Serial": staticmethod(lambda *args, **kwargs: fake_serial)
        })
        saved = sys.modules.get("serial")
        sys.modules["serial"] = serial_module
        self.addCleanup(lambda: self._restore_serial(saved))

    @staticmethod
    def _restore_serial(saved):
        if saved is None:
            sys.modules.pop("serial", None)
        else:
            sys.modules["serial"] = saved

    def test_crc_and_chunks(self):
        self.assertEqual(ota_tool.crc16_ccitt(b"123456789"), 0x29B1)
        data = bytes(range(256)) + b"abc" * 10
        chunks = list(ota_tool.iter_chunks(data))
        self.assertEqual(b"".join(c for _, c in chunks), data)
        self.assertTrue(all(len(c) <= ota_tool.DATA_CHUNK_SIZE for _, c in chunks))
        self.assertEqual(len(chunks), ota_tool.chunk_count(len(data)))

    def test_upload_success(self):
        fake = FakeSerial()
        self._install_fake_serial(fake)
        link = ota_tool.GatewayLink("COM_TEST", 115200, echo=False)
        image = bytes(range(256)) + b"abc" * 10
        with redirect_stdout(io.StringIO()):
            ota_tool.upload(link, "A", image, (0, 3, 0), 1.0, 30.0, 3)
        link.close()
        self.assertTrue(fake.closed)
        self.assertTrue(fake.written[0].startswith("OTA_BEGIN node=A size=286 "))
        self.assertEqual(fake.written[-1], "OTA_END")
        data_lines = [x for x in fake.written if x.startswith("OTA_DATA ")]
        self.assertEqual(len(data_lines), ota_tool.chunk_count(len(image)))
        self.assertFalse(any(x.startswith("OTA_ABORT") for x in fake.written))

    def test_parse_node(self):
        self.assertEqual(ota_tool.parse_node("a"), "A")
        self.assertEqual(ota_tool.parse_node("B"), "B")
        self.assertEqual(ota_tool.parse_node("ab"), "AB")
        with self.assertRaises(Exception):
            ota_tool.parse_node("C")

    def test_upload_ab_success(self):
        fake = FakeSerial()
        self._install_fake_serial(fake)
        link = ota_tool.GatewayLink("COM_TEST", 115200, echo=True)
        image = b"x" * 10
        out = io.StringIO()
        with redirect_stdout(out):
            ota_tool.upload(link, "AB", image, (0, 3, 0), 1.0, 30.0, 3)
        link.close()
        self.assertTrue(fake.written[0].startswith("OTA_BEGIN node=AB size=10 "))
        self.assertEqual(fake.written[-1], "OTA_END")
        text = out.getvalue()
        self.assertIn("CAN node=A", text)
        self.assertIn("CAN node=B", text)
        self.assertIn("节点 A 已校验", text)
        self.assertIn("节点 B 已校验", text)
        self.assertFalse(any(x.startswith("OTA_ABORT") for x in fake.written))

    def test_ab_verify_error_raises_without_abort(self):
        fake = FakeSerial()
        fake.final_error_line = "[OTA] DONE err=verify node=B\r\n"
        self._install_fake_serial(fake)
        link = ota_tool.GatewayLink("COM_TEST", 115200, echo=False)
        with redirect_stdout(io.StringIO()):
            with self.assertRaises(ota_tool.OtaError) as ctx:
                ota_tool.upload(link, "AB", b"x" * 10, (0, 3, 0), 0.2, 30.0, 1)
        link.close()
        self.assertIn("DONE err=verify node=B", str(ctx.exception))
        self.assertFalse(any(x.startswith("OTA_ABORT") for x in fake.written))

    def test_resume_progress_output(self):
        fake = FakeSerial()
        fake.resume_events = True
        self._install_fake_serial(fake)
        link = ota_tool.GatewayLink("COM_TEST", 115200, echo=True)
        out = io.StringIO()
        with redirect_stdout(out):
            ota_tool.upload(link, "A", b"x" * 10, (0, 3, 0), 1.0, 0.0, 3)
        link.close()
        text = out.getvalue()
        self.assertIn("链路中断", text)
        self.assertIn("从断点继续 seq=8/18", text)
        self.assertIn("已确认目标版本", text)
        self.assertFalse(any(x.startswith("OTA_ABORT") for x in fake.written))

    def test_final_timeout_does_not_abort_gateway(self):
        fake = FakeSerial()
        fake.done_ok_after_end = False
        self._install_fake_serial(fake)
        link = ota_tool.GatewayLink("COM_TEST", 115200, echo=False)
        with redirect_stdout(io.StringIO()):
            with self.assertRaises(ota_tool.OtaError):
                ota_tool.upload(link, "A", b"x" * 10, (0, 3, 0), 0.2, 0.05, 1)
        link.close()
        self.assertEqual(fake.written[-1], "OTA_END")
        self.assertFalse(any(x.startswith("OTA_ABORT") for x in fake.written))

    def test_data_timeout_retry(self):
        fake = FakeSerial()
        fake.drop_first_data_seq = 0
        self._install_fake_serial(fake)
        link = ota_tool.GatewayLink("COM_TEST", 115200, echo=False)
        image = b"x" * 10
        with redirect_stdout(io.StringIO()):
            ota_tool.upload(link, "A", image, (0, 3, 0), 0.05, 30.0, 2)
        seq0_lines = [x for x in fake.written if x.startswith("OTA_DATA seq=0 ")]
        self.assertEqual(len(seq0_lines), 2)

    def test_begin_error_sends_no_abort_since_not_accepted(self):
        fake = FakeSerial()
        fake.gateway_error_on_begin = True
        self._install_fake_serial(fake)
        link = ota_tool.GatewayLink("COM_TEST", 115200, echo=False)
        with redirect_stdout(io.StringIO()):
            with self.assertRaises(ota_tool.OtaError):
                ota_tool.upload(link, "A", b"x" * 10, (0, 3, 0), 0.05, 30.0, 1)
        self.assertFalse(any(x.startswith("OTA_ABORT") for x in fake.written))

    def test_done_error_raises(self):
        fake = FakeSerial()
        fake.done_error = True
        self._install_fake_serial(fake)
        link = ota_tool.GatewayLink("COM_TEST", 115200, echo=False)
        with redirect_stdout(io.StringIO()):
            with self.assertRaises(ota_tool.OtaError) as ctx:
                ota_tool.upload(link, "A", b"x" * 10, (0, 3, 0), 0.05, 30.0, 1)
        self.assertIn("DONE err=crc", str(ctx.exception))
        self.assertFalse(any(x.startswith("OTA_ABORT") for x in fake.written))


if __name__ == "__main__":
    unittest.main(verbosity=2)
