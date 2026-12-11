UNO R4 WiFi 家用备忘录终端 - 字库工具
====================================

文件
----
1. FontBurner_24LC512.ino  烧录到 UNO R4 WiFi 的临时程序
2. generate_gb2312_font.py 在电脑上把 TTF/TTC 中文字体转换为 12x12 GB2312 字库
3. upload_font.py            通过 USB 串口把字库写入 0x50-0x52

24LC512 地址分配
----------------
0x50：字库第 1 段，偏移 0       - 65535
0x51：字库第 2 段，偏移 65536   - 131071
0x52：字库第 3 段，偏移 131072  - 196271
      0xFFF0 地址写入 FNT12X12 完成标志
0x53：应用记录，最多 40 条备忘录 + 40 条购物清单 + 40 条每周任务

字库格式
--------
GB2312 编码范围：A1A1 - F7FE（87 x 94 = 8178 个码位）
每个字模：12 x 12 像素，按行存储，每行 2 字节，共 24 字节。
每行采用 XBM 位序：最低位对应最左边像素。
总大小：8178 x 24 = 196272 字节。

接线
----
UNO R4 WiFi SDA -> 四颗 24LC512 SDA
UNO R4 WiFi SCL -> 四颗 24LC512 SCL
四颗 EEPROM VCC -> 5V（确认所用模块允许 5V）
四颗 EEPROM GND -> GND
地址脚 A2/A1/A0：
  0x50: 0 0 0
  0x51: 0 0 1
  0x52: 0 1 0
  0x53: 0 1 1
WP 全部接 GND，允许写入。
所有芯片共用 SDA/SCL；总线需有合适上拉，避免每块模块都叠加过多上拉电阻。

生成字库（Windows 示例）
-----------------------
1. 安装 Python 3。
2. 安装 Pillow：
   py -m pip install pillow
3. 运行（黑体示例）：
   py generate_gb2312_font.py --font C:\Windows\Fonts\simhei.ttf --output font_gb2312_12x12.bin
   也可以尝试 C:\Windows\Fonts\simsun.ttc
4. 输出文件必须为 196272 字节。

烧录步骤
--------
1. 暂时断开打印机串口不是必须，但建议保留 USB 调试连接。
2. Arduino IDE 选择 Arduino UNO R4 WiFi，打开并烧录 FontBurner_24LC512.ino。
3. 关闭 Arduino IDE 串口监视器。
4. 安装 pyserial：
   py -m pip install pyserial
5. 执行：
   py upload_font.py COM8 font_gb2312_12x12.bin
   把 COM8 换成 UNO R4 WiFi 实际串口号。
6. 等待上传进度到 100%，出现 Font programming complete。
7. 再烧录 FridgeTodo_UNO_R4_WiFi.ino。

重要
----
- 烧录期间不要断电或拔 USB/I2C。
- 字库写入只覆盖 0x50-0x52，不会覆盖 0x53 的应用记录。
- 主程序启动时检查 0x52:0xFFF0 的 FNT12X12 标志；没有标志时 OLED 会提示 FONT NOT INSTALLED。
- 如果重新生成不同字体，重新运行烧录流程即可。
