#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
send_frames.py - test Modbus frames for Command_vector register map.

  py tools/send_frames.py COM4                 # print AND send, show answers
  py tools/send_frames.py COM4 --write         # also test write/restore (safe regs)
  py tools/send_frames.py COM4 --broadcast     # use broadcast address 0 (write only)
  py tools/send_frames.py COM4 --slave 7       # custom slave address (default 0)
  py tools/send_frames.py                      # print hex frames only (no sending)
"""
import struct, sys, time
try:
    import serial
except ImportError:
    serial = None

def crc16(d):
    c = 0xFFFF
    for b in d:
        c ^= b
        for _ in range(8):
            c = (c >> 1) ^ 0xA001 if (c & 1) else c >> 1
    return c

def add_crc(b):
    c = crc16(b)
    return b + bytes([c & 0xFF, c >> 8])

def verify_crc(frame):
    """Return True if CRC is valid."""
    if len(frame) < 3:
        return False
    expected = crc16(frame[:-2])
    actual = frame[-2] | (frame[-1] << 8)
    return expected == actual

def rd(fn, addr, cnt, slave):
    return add_crc(bytes([slave, fn, addr >> 8, addr & 0xFF, cnt >> 8, cnt & 0xFF]))

def wr6(addr, val, slave):
    return add_crc(bytes([slave, 0x06, addr >> 8, addr & 0xFF, val >> 8, val & 0xFF]))

def wr16(addr, vals, slave):
    data = b"".join(struct.pack(">H", v) for v in vals)
    return add_crc(bytes([slave, 0x10, addr >> 8, addr & 0xFF,
                          len(vals) >> 8, len(vals) & 0xFF, len(data)]) + data)

def hx(b):
    return " ".join("%02X" % x for x in b)

# NOTE: для 0x0C (Read Log) ответ содержит cnt*40 байт данных + 3 заголовок + 2 CRC
def xfer(ser, frame, idle_ms=15, total_ms=300):
    """Send one frame, read until the line is idle for idle_ms.

    Returns (raw, t_first_ms, t_total_ms).  t_first_ms is the real answer
    latency (first byte), t_total_ms includes the trailing idle window.
    An answer is normally 7..165 bytes, so reading a fixed 300 bytes with
    the port timeout (the old behaviour) added a fake ~50 ms to every row.
    """
    ser.reset_input_buffer()
    t0 = time.time()
    ser.write(frame)
    ser.flush()

    buf = bytearray()
    t_first = None
    t_last = t0

    while (time.time() - t0) * 1000.0 < total_ms:
        b = ser.read(1)
        now = time.time()
        if b:
            if t_first is None:
                t_first = (now - t0) * 1000.0
            buf += b
            t_last = now
        elif t_first is not None and (now - t_last) * 1000.0 >= idle_ms:
            break

    return bytes(buf), t_first, (time.time() - t0) * 1000.0


# Тестовая запись MAC в таблицу Config_ble (SNS_Ble_Type, слот 0).
# Раскладка (байтовое окно, пара байт регистра - big-endian):
#   0x0100        poll_period_s (2 Б)
#   0x0101        adv_power (старший байт) + slot_count (младший)
#   0x0102..0104  slot[0].mac_addr[0..5]  (байты 4..9)
#   0x0105        slot[0].type (старший байт) + slot[1].mac_addr[0] (младший)
# Без save_config (0x004D) таблица живёт только в RAM до перезагрузки.
TEST_MAC = (0x11, 0x22, 0x33, 0x44, 0x55, 0x66)
TEST_DEV_TYPE = 1       # connect_dev_type_t: CONNECT_DEV_BEACON


def mac_regs(mac):
    """MAC[6] -> три регистра по два байта (big-endian)."""
    return [(mac[0] << 8) | mac[1], (mac[2] << 8) | mac[3], (mac[4] << 8) | mac[5]]


def make_frame_log_read(slave, ptr=0, cnt=4):
    """Кадр 0x0C: 10 байт = [slave, 0x0C, ptr(4B BE), cnt(2B BE)] + CRC."""
    import struct
    data = struct.pack(">BB I H", slave, 0x0C, ptr, cnt)
    # struct ">BB I H" = 1+1+4+2 = 8 байт данных
    crc = crc16(data)
    return data + struct.pack("<H", crc)

def make_cases(slave):
    cases = [
        ("link: hole 0x0000",            rd(0x03, 0x0000, 1, slave),  "exc 02"),
        ("com block1 0x0001 x30",        rd(0x03, 0x0001, 30, slave), "60 data bytes"),
        ("com block2 0x0020 x17",        rd(0x03, 0x0020, 17, slave), "34 data bytes"),
        ("com block3 0x0043 x25",        rd(0x03, 0x0043, 25, slave), "50 data bytes, flags=0"),
        ("Build_type 0x0001",            rd(0x03, 0x0001, 1, slave),  "build id"),
        ("working_hours 0x0020 x2",      rd(0x03, 0x0020, 2, slave),  "u32 Lo/Hi, ticks up"),
        ("archive ptrs 0x0026 x4",       rd(0x03, 0x0026, 4, slave),  "Beggin/Current"),
        ("temp calib 0x002B x3",         rd(0x03, 0x002B, 3, slave),  "temp, flag_temp"),
        ("press calib 0x002E x3",        rd(0x03, 0x002E, 3, slave),  "pressure, flag_pressure"),
        ("appkey 0x0031 x8",             rd(0x03, 0x0031, 8, slave),  "16 bytes"),
        ("deveui 0x0039 x4",             rd(0x03, 0x0039, 4, slave),  "8 bytes"),
        ("ble cfg 0x0100 x8",            rd(0x03, 0x0100, 8, slave),  "poll/adv/slots + slots"),
        ("ble cfg 0x0100 x37",           rd(0x03, 0x0100, 37, slave), "74 bytes (SNS_Ble_Type)"),
        ("in_map sensors 0x0001 x38",    rd(0x04, 0x0001, 38, slave), "0x0001..0x0026"),
        ("in_map AVIS 0x0100 x7",        rd(0x04, 0x0100, 7, slave),  "Connected_device 0x0100..0x0106"),
        ("in_map BLE tel 0x0107 x19",    rd(0x04, 0x0107, 19, slave), "0x0107..0x0119 own_mac..bracelet"),
        ("in_map beacons 0x011A x40",    rd(0x04, 0x011A, 40, slave), "0x011A..0x0141 (16 x 5 B)"),
        ("in_map ppe 0x0142 x24",        rd(0x04, 0x0142, 24, slave), "0x0142..0x0159 (8 x 6 B)"),
        ("in_map hole 0x0027",           rd(0x04, 0x0027, 1, slave),  "exc 02 (0x04 only in_map)"),
        ("in_map hole 0x015A",           rd(0x04, 0x015A, 1, slave),  "exc 02 (past ppe)"),
        ("in_map holding 0x0043",        rd(0x04, 0x0043, 1, slave),  "exc 02 (strict tables)"),
        ("sensors T/H/P 0x0007 x6",      rd(0x04, 0x0007, 6, slave),  "3 floats"),
        ("battery 0x0005 x2",            rd(0x04, 0x0005, 2, slave),  "percent, mV"),
        ("counters 0x0017 x16",          rd(0x04, 0x0017, 16, slave), "8 x u32"),
        ("hole 0x003D",                  rd(0x03, 0x003D, 1, slave),  "exc 02"),
        ("hole 0x005D",                  rd(0x03, 0x005D, 1, slave),  "exc 02"),
        ("hole 0x0070",                  rd(0x03, 0x0070, 1, slave),  "exc 02"),
        ("hole 0x015D",                  rd(0x03, 0x015D, 1, slave),  "exc 02 (past Config_ble)"),
        ("hole 0x0F00",                  rd(0x03, 0x0F00, 1, slave),  "exc 02"),
        ("bad function 0x08",            rd(0x08, 0x0001, 1, slave),  "exc 01"),
        ("log read ptr0 x4",             make_frame_log_read(slave, 0, 4),  "expect: 3 + cnt*40 + 2 bytes"),
        ("log find time",                add_crc(bytes([slave, 0x14]) +
                                         struct.pack(">II", 0, 0xFFFFFFFF)), "ptr_from/to"),
    ]
    
    write_cases = [
        ("wr6  TimeLedStatePeriod=100",  wr6(0x000D, 100, slave),     "echo 6 bytes"),
        ("read back 0x000D",             rd(0x03, 0x000D, 1, slave),  "100"),
        ("wr16 Immobility 0x0019 x3",    wr16(0x0019, [1, 60, 30], slave), "echo 6 bytes"),
        ("read back 0x0019 x3",          rd(0x03, 0x0019, 3, slave),  "1, 60, 30"),
        # --- тестовая MAC-таблица Config_ble (слот 0, без save_config) -------
        ("wr adv/slots 0x0101",          wr16(0x0101, [(8 << 8) | 1], slave), "adv_power=8, slot_count=1"),
        ("wr MAC slot0 0x0102 x3",       wr16(0x0102, mac_regs(TEST_MAC), slave), "11:22:33:44:55:66"),
        ("wr type slot0 0x0105",         wr16(0x0105, [TEST_DEV_TYPE << 8], slave), "type=CONNECT_DEV_BEACON"),
        ("read back 0x0101 x5",          rd(0x03, 0x0101, 5, slave),  "0801 1122 3344 5566 0300"),
    ]
    
    return cases, write_cases

def main():
    args = sys.argv[1:]
    do_write = "--write" in args
    broadcast = "--broadcast" in args
    
    # Parse --slave N
    slave = 0  # default (broadcast; прибор принимает 0x00 и отвечает)
    if "--slave" in args:
        idx = args.index("--slave")
        if idx + 1 < len(args):
            try:
                slave = int(args[idx + 1])
                args = args[:idx] + args[idx+2:]  # remove --slave and value
            except ValueError:
                print("Error: --slave requires numeric value"); return 2
        else:
            print("Error: --slave requires value"); return 2
    
    # Remove flags from args
    args = [a for a in args if not a.startswith("--")]
    
    port = args[0] if args else None
    
    if broadcast:
        slave = 0
        print("BROADCAST MODE: slave=0 (no response expected)")
    
    cases, write_cases = make_cases(slave)
    cases = cases + (write_cases if do_write else [])

    ser = None
    if port:
        if serial is None:
            print("pyserial missing: py -m pip install pyserial"); return 2
        # Small timeout: xfer() polls one byte at a time and times the first
        # byte.  With timeout=0.05 every read(1) could block up to 50 ms.
        ser = serial.Serial(port, 115200, timeout=0.005)
        print("port=%s 115200 8N1 slave=%d\n" % (port, slave))
    else:
        print("PRINT-ONLY: no COM port given - frames NOT sent.")
        print("            To write: py tools/send_frames.py COMx --write\n")

    for name, frame, expect in cases:
        # Verify TX CRC
        tx_crc_ok = verify_crc(frame)
        print("%-30s TX: %-58s  expect: %s  CRC: %s" % (
            name, hx(frame), expect, "OK" if tx_crc_ok else "BAD"))
        
        if ser:
            raw, t_first, t_total = xfer(ser, frame)
            retries = 0

            # On this USB-RS485 link roughly one frame in ten is lost even
            # when the device answers every solo request (20/20).  One retry
            # makes the run deterministic: 20/20 with a single resend.
            while (not broadcast) and ((not raw) or (not verify_crc(raw))) and (retries < 2):
                retries += 1
                time.sleep(0.005)
                raw, t_first, t_total = xfer(ser, frame)
            
            if not raw:
                if broadcast:
                    print("%-30s RX: (no response - broadcast)  wait=%.1f ms" % ("", t_total))
                else:
                    print("%-30s RX: (empty)  wait=%.1f ms  retry=%d" % ("", t_total, retries))
            else:
                rx_crc_ok = verify_crc(raw)
                print("%-30s RX: %s  first=%.1f ms  total=%.1f ms  retry=%d  CRC: %s" % (
                    "", hx(raw[:24]) + (" ..." if len(raw) > 24 else ""),
                    t_first, t_total, retries, "OK" if rx_crc_ok else "BAD"))
                if len(raw) >= 3 and (raw[1] & 0x80):
                    print("%-30s     exception 0x%02X" % ("", raw[2]))
            print()

    if ser:
        ser.close()
    return 0

if __name__ == "__main__":
    sys.exit(main())