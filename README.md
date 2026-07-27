# STM32 UART Bootloader

基于 STM32F103C8T6 的串口 Bootloader，支持通过 UART 接收新固件写入 Flash，CRC32 校验，升级失败防变砖。

## 工作流程

```
上电 / 复位
    ↓
Bootloader 启动 (0x08000000)
    ↓
检查 App 有效性（MSP 校验）
    ↓
3 秒内收到 'U'？
├── 是 → 进入升级模式
│         ├── 接收固件大小 + CRC32
│         ├── 擦除 App Flash 区域
│         ├── 逐 1KB 接收 + 写入 + ACK
│         ├── 从 Flash 读回计算 CRC32
│         ├── 校验通过 → 跳转 App
│         └── 校验失败 → 擦除坏固件 → 重试
└── 否 → 跳转 App (0x08004000)
```

## Flash 分区

```
0x08000000 ┌────────────────────┐
           │  Bootloader (16KB) │
0x08004000 ├────────────────────┤
           │     App (48KB)     │
0x0800FFFF └────────────────────┘
```

## 升级协议

```
PC                          Bootloader
 │                              │
 │       ◄── "READY\n" ────────│
 │── 4B 固件大小 ──────────────►│
 │── 4B CRC32 ────────────────►│
 │       ◄── "ERASE_OK\n" ────│
 │── 1024B 数据包 ────────────►│
 │       ◄── "OK n/total\n" ──│
 │       ...                    │
 │       ◄── "VERIFY_OK\n" ───│
 │       ◄── "DONE\n" ────────│
```

## 安全机制

| 机制 | 说明 |
|------|------|
| MSP 校验 | 跳转前验证 App 区首字是否指向 RAM |
| CRC32 校验 | 写入后从 Flash 读回重算，与 PC 端比对 |
| 失败擦除 | CRC 不匹配自动擦除坏固件，防止跳转到损坏代码 |
| 超时重试 | 传输超时不死机，最多重试 3 次 |
| 无 App 检测 | Flash 为空时自动进入升级模式 |

## 跳转机制

```c
void JumpToApp(uint32_t app_addr)
{
    __disable_irq();                          // 关中断
    HAL_DeInit();                             // 复位外设
    __set_MSP(*(__IO uint32_t*)app_addr);     // 设 MSP
    ((void(*)(void)) *(__IO uint32_t*)(app_addr + 4))(); // 跳转
}
```

App 端需在 `system_stm32f1xx.c` 中设置：
```c
#define VECT_TAB_OFFSET  0x00004000U    // 中断向量表偏移
```

## Python 上位机工具

```bash
pip install pyserial
python send_firmware.py COM3 App.bin
```

输出示例：
```
Firmware: App.bin
Size: 12288 bytes, CRC32: 0xA1B2C3D4
Waiting for READY...
  < READY
Sent size=12288, CRC=0xA1B2C3D4
  < ERASE_OK
  < OK 1024/12288
  < OK 2048/12288
  ...
  < VERIFY_OK
=== CRC verified, upgrade SUCCESS! ===
```

## 目录结构

```
Bootloader/
├── Core/Src/main.c       — Bootloader 主逻辑（Flash 擦写 + 升级 + 跳转）
├── Core/Inc/             — 头文件
└── MDK-ARM/              — Keil 工程文件
send_firmware.py          — Python 固件发送工具
.gitignore
```

## 开发环境

- Keil MDK V5 (ARMCC V5.06)
- STM32CubeMX
- Python 3.x + pyserial

## 作者

高鑫 | 2026.07
