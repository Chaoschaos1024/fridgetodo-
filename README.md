# UNO R4 Home Console · 家用信息终端

基于 Arduino UNO R4 WiFi 与 SP-RMD8-C 微型热敏打印机的家用备忘录 / 购物清单 / 每周任务终端。设备自带 OLED 中文滚动显示、网页管理界面、实体按键一键打印，所有记录掉电保存。

![front](pic/front.jpg)
![web](pic/web.png)

## 功能

- **三类记录**：备忘录、购物清单、每周任务，各最多 40 条
- **网页管理**：手机或电脑浏览器访问设备 IP，添加 / 完成 / 删除记录
- **实体按键**：按下按键，一键打印全部记录
- **OLED 显示**：128x64 SSD1309，中文 12x12 字库，三界面自动轮播，超长内容水平换行、垂直滚动
- **每周一自动重置**：每周任务在周一自动恢复为未完成
- **掉电保存**：记录存于外部 I2C EEPROM（0x53），字库存于 0x50–0x52
- **热敏打印**：SP-RMD8-C，支持中文 GB2312 打印

## 硬件清单

| 部件 | 型号 / 规格 | 说明 |
| :--- | :--- | :--- |
| 主控 | Arduino UNO R4 WiFi | 自带 Wi-Fi，5V 逻辑 |
| 打印机 | SP-RMD8-C 微型热敏打印机 | 串口 57600 bps |
| 显示屏 | JMD2.42IIC | 带复位引脚，地址 0x3C 或 0x3D |
| PCB | 自行打样焊接 `pcb/` 下的文件 | I2C 上拉电阻可以不焊接 |
| 按键 | 12mm 金属按钮，自复位带灯 | 接线到自制 PCB 上 |
| 电源 | **9V / 3A 圆孔电源** | 给打印机与整机供电，务必满足 3A |
| 外壳 | 3D 打印 `case/` 下的文件 | 需要开启支撑 |
| 灰排线 | 2x5，间距 2.54 | 长度 10cm 即可 |
| 螺丝 | M2x3mm 四颗，M3x10mm 八颗 | 用于固定屏幕与外壳 |

> **电源注意**：热敏打印机打印瞬间电流较大，9V/3A 是底线。使用电流不足的电源会导致打印缺行、复位或 Wi-Fi 断连。

## 目录结构

```text
code/deepseek/          主程序 deepseek.ino
doc/                    打印机说明书
pcb/                    原理图、BOM、Gerber、引脚短接注意
pic/                    成品照片
tools/                  烧录与维护工具
case/                   外壳 STEP 模型
```

## 自制 PCB

- PCB 上有两组 2x5 排针，针对不同的灰色排线。若排线插其中一组不行，可以换另一组。
- **千万不要**使用热敏打印机的 RS-232 接口与该 PCB 对接，有可能烧掉 UNO R4，必须使用 TTL 接口对接。
- 若电源不是 9V，务必使用板子上的 2x2 接口外接一个降压模块，降压到 9V 给热敏打印机使用。
- PCB 上的电阻都可以不贴片，但 EEPROM **必须为 24LC512**，否则容量不足。
- LED 引脚有两个，其中一个串了电阻，另一个没有，适应不同灯珠亮度。
- 如果按键上的 LED 不亮，反接一下。

## 打印外壳

- 外壳内部有磁铁固定位，使用直径 16mm、厚度 5mm、中孔 3.5mm 的磁铁，用量 8 个，对应 M3 沉头螺丝固定。
- 外壳内部有挂孔，方便挂接固定；在不使用磁铁固定时，使用两颗钉子固定。
- 屏幕的固定使用四颗 M2 螺丝，长度为 3mm；如果有晃动，添加少量热熔胶。
- 打印机机头插入模型后，打开打印机前盖，左右各有螺丝，拧紧即可固定热敏打印机。

## 首次使用步骤

### 1. 升级 UNO R4 WiFi 模块固件（重要）

UNO R4 WiFi 板载的 ESP32-S3 Wi-Fi 模块出厂固件较旧，旧固件在长时间运行、频繁 HTTP 请求时容易出现断连或卡死。**首次使用前必须升级到最新固件**。

1. 断开打印机和其他外设，仅保留 USB 连接。
2. 进入 `tools/unor4wifi-update-windows/`。
3. 双击运行 `update.bat`，按提示选择 UNO R4 WiFi 的串口。
4. 等待进度到 100%，工具会调用 `bin/espflash.exe` 写入 `firmware/UNOR4-WIFI-S3-0.6.1.bin`。
5. 升级完成后拔插 USB，重新上电。

> 升级期间不要断电、不要拔 USB。升级后 Wi-Fi 连接的稳定性会明显改善。

### 2. 写入中文字库

OLED 显示中文依赖外部 EEPROM 中的 12x12 GB2312 字库。字库写入 0x50–0x52，不影响 0x53 的记录。

1. 安装 Python 3 与依赖：

   ```bash
   py -m pip install pillow pyserial
   ```

2. 进入 `tools/UNO_R4_HomeConsole_FontTools/`。

3. 如需重新生成字库（可选，仓库已附带 `font_gb2312_12x12.bin`）：

   ```bash
   py generate_gb2312_font.py --font C:\Windows\Fonts\simhei.ttf --output font_gb2312_12x12.bin
   ```

   输出文件必须为 **196272 字节**。

4. 用 Arduino IDE 打开并烧录 `FontBurner_24LC512/FontBurner_24LC512.ino`。

5. 关闭 Arduino IDE 串口监视器，执行：

   ```bash
   py upload_font.py COM8 font_gb2312_12x12.bin
   ```

   把 `COM8` 换成实际串口。等待出现 `Font programming complete`。

6. 烧录主程序 `code/deepseek/deepseek.ino`。

详细说明见 `tools/UNO_R4_HomeConsole_FontTools/README_烧录说明.txt`。

### 3. 烧录主程序

用 Arduino IDE 打开 `code/deepseek/deepseek.ino`，开发板选择 **Arduino UNO R4 WiFi**，上传。串口监视器 115200 可看到启动日志、`[HB]` 心跳和存储计数。

### 4. 配置 Wi-Fi

修改主程序顶部：

```cpp
static const char WIFI_SSID[] = "你的Wi-Fi名";
static const char WIFI_PASSWORD[] = "你的Wi-Fi密码";
```

连不上路由器时设备会自动进入 AP 模式，SSID 为 `FridgeTodo`，密码见 `AP_PASSWORD`。开机后 OLED 顶部显示设备 IP，浏览器访问该 IP 即可打开管理页面。
需要注意的是，浏览器登陆时必须使用http，而非https，例如我的就是：http://192.168.0.121/ 你的ip地址可能不同，但是不要使用https

## 为什么用 EEPROM 而不是内置 Flash

本项目用四颗 24LC512 外部 EEPROM 存储字库和记录，原因有三：

1. **字库体积大**：12x12 GB2312 字库共 8178 个码位 × 24 字节 = **196272 字节**，接近 UNO R4 WiFi 全部 256 KB Flash。放进内置 Flash 会挤占程序空间，且 UNO R4 的 Flash 擦写寿命和操作方式不适合频繁读写。
2. **记录需要频繁擦写**：添加、完成、删除、每周重置都会写记录。内置 Flash 按扇区擦除、寿命有限，频繁写会加速磨损；24LC512 支持字节级写入和百万次擦写，更适合这种小数据高频更新场景。
3. **存货**：我手头有充足的 24LC512 芯片，用外部 EEPROM 既消化库存，又把“字库”和“记录”物理分离——字库写入一次基本不动，记录区独立擦写，互不影响。I2C 总线四颗芯片共用两根线，接线简单，地址靠 A2/A1/A0 区分，扩展方便。

## 常见问题

- **OLED 不亮**：串口看 `[OLED TEST]` 是否扫描到 0x3C/0x3D。没有则检查 SDA/SCL、VCC/GND 和上拉电阻；有地址但不显示，检查复位引脚配置。
- **中文显示为方框**：字库未写入或 `0x52:0xFFF0` 的 `FNT12X12` 标志缺失，重新执行字库烧录流程。
- **打印中文乱码**：打印机需支持 GB2312 中文模式，主程序已发送 `FS &` / `FS .` 切换。若仍乱码，确认打印机波特率与 `PRINTER_BAUD` 一致（57600）。
- **网页卡顿或刷新卡死**：确认已升级 Wi-Fi 模块固件；主程序已对 HTTP 请求加 3 秒预算和断连检测。
- **打印缺行或复位**：电源电流不足，更换 9V/3A 电源。

## 许可

个人项目，硬件与代码可自由参考修改。打印机说明书版权归 SPRT 思普瑞特所有。