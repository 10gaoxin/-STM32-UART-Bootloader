"""
STM32 Bootloader 固件发送工具（v2 含 CRC32 校验）
用法：python send_firmware.py COM3 App.bin
"""
import serial
import sys
import time
import struct
import binascii

def crc32_calc(data):
    return binascii.crc32(data) & 0xFFFFFFFF

def main():
    if len(sys.argv) != 3:
        print("Usage: python send_firmware.py <COM_PORT> <BIN_FILE>")
        print("Example: python send_firmware.py COM3 App.bin")
        sys.exit(1)

    port = sys.argv[1]
    bin_file = sys.argv[2]

    with open(bin_file, 'rb') as f:
        firmware = f.read()

    fw_size = len(firmware)
    fw_crc = crc32_calc(firmware)
    print(f"Firmware: {bin_file}")
    print(f"Size: {fw_size} bytes, CRC32: 0x{fw_crc:08X}")

    ser = serial.Serial(port, 115200, timeout=15)
    time.sleep(0.1)

    # Step 1: 等 READY
    print("\nWaiting for READY...")
    while True:
        line = ser.readline().decode('utf-8', errors='ignore').strip()
        if line:
            print(f"  < {line}")
        if "READY" in line:
            break

    # Step 2: 发送固件大小 + CRC32（共 8 字节）
    ser.write(struct.pack('<I', fw_size))
    ser.write(struct.pack('<I', fw_crc))
    print(f"Sent size={fw_size}, CRC=0x{fw_crc:08X}")

    # 等 ERASE_OK
    while True:
        line = ser.readline().decode('utf-8', errors='ignore').strip()
        if line:
            print(f"  < {line}")
        if "ERASE_OK" in line:
            break
        if "ERROR" in line:
            print("FAILED!")
            ser.close()
            sys.exit(1)

    # Step 3: 逐包发送
    PACKET_SIZE = 1024
    sent = 0
    while sent < fw_size:
        chunk = firmware[sent:sent+PACKET_SIZE]
        ser.write(chunk)
        sent += len(chunk)

        line = ser.readline().decode('utf-8', errors='ignore').strip()
        if line:
            print(f"  < {line}")
        if "ERROR" in line:
            print("FAILED!")
            ser.close()
            sys.exit(1)

    # 等校验结果
    while True:
        line = ser.readline().decode('utf-8', errors='ignore').strip()
        if line:
            print(f"  < {line}")
        if "VERIFY_OK" in line:
            print("\n=== CRC verified, upgrade SUCCESS! ===")
            break
        if "VERIFY_FAIL" in line:
            print("\n=== CRC MISMATCH! Firmware corrupted. ===")
            break
        if "DONE" in line:
            break

    ser.close()

if __name__ == '__main__':
    main()
