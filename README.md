# linux7.2.2-alioth-mainline

适用于小米 Redmi K40 / POCO F3（`alioth`，高通 SM8250）的 Linux 7.2.2 主线内核移植。

基于上游 Linux 7.2.2：  
https://www.kernel.org

本仓库仅维护内核部分（内核源码、设备树、内核配置与 `build.sh` 编译打包脚本）。根文件系统（rootfs）、initramfs 构建与闭源设备固件提取脚本由外部独立维护。

## 硬件支持

下表列出当前内核树已集成的硬件适配。部分子系统需要从原厂安卓系统提取的闭源设备固件（`adsp`、`cdsp`、`a650`、`ath11k`、功放校准等）。

| 子系统 | 实现内容 | 说明 |
|---|---|---|
| 平台 / SoC | `sm8250-xiaomi-alioth.dts`、PM8150 / PM8150B / PM8150L / PM8008、`dmi_dt` | 内置 PM8xxx RTC；支持 ABL `reboot bootloader`；DT 合成 SMBIOS 3.3.0（LPDDR5/DMI） |
| 显示面板 | `panel-samsung-ams667xx01`、`dispcc-sm8250`、`msm_dsi` | FHD+ 120Hz DSC Command Mode；同步高速背光与命令模式忙等防闪屏 |
| GPU | Adreno 650、LPDDR5 `gfx-mem` DDR 带宽投票 | 需要用户态 / initramfs 提供 `a650` 固件 |
| 触控与震动 | `ft8756`（SPI 触控）、`aw8697`（I2C11 X 轴线性马达） | 模块化编译（`m`）；`aw8697` 原生支持 `EV_FF`/`FF_RUMBLE` |
| 音频 | SM8250 ASoC、双 CS35L41 功放、WCD9380 SoundWire、`q6asm-dai`、`cs_dsp` | 扬声器 + 内置立体声麦 + USB-C 模拟耳机；修复 24-bit `S32_LE` 对齐与不兼容系数块保护 |
| 充电与电量计 | `qcom_pm8150b_charger`（SMB5 内置）、`qcom_fg` | 5V/3A 与 9V/3A USB-PD、3.5A FCC、4.46V FV 与硬件热限流保护 |
| 无线与外设 | QCA6390 Wi-Fi（`ath11k_pci`）与蓝牙、USB-C（`fsa4480`）、NFC（`pn553`）、红外 LED | 需要对应设备固件 |
| 摄像头 | DTS 启用 IMX355；`camss` 跳过已禁用远端节点 | IMX582 / S5K5E9 默认禁用 |

## Release

预编译内核发布：

https://github.com/Techuouo520/linux7.2.2-alioth-mainline/releases

## 依赖

```bash
sudo apt install bc bison clang device-tree-compiler dwarves flex libelf-dev libssl-dev lld llvm make mkbootimg
```

仅编译内核时可不安装 `mkbootimg`；打包 Android `boot.img` 时需要 `mkbootimg`。

## 编译

克隆仓库并使用 `./build.sh` 编译：

```bash
git clone https://github.com/Techuouo520/linux7.2.2-alioth-mainline.git
cd linux7.2.2-alioth-mainline
./build.sh kernel
./build.sh modules
```

`./build.sh` 常用命令：

| 命令 | 说明 |
|---|---|
| `./build.sh kernel` | 编译 `Image.gz`、模块与 `sm8250-xiaomi-alioth.dtb` |
| `./build.sh modules` | 安装裁剪后的模块到 `build/modules/lib/modules/7.2.2-alioth` |
| `./build.sh bootimg --ramdisk <initrd.img>` | 打包 Android `boot.img`（alioth ABL header v2） |
| `./build.sh menuconfig` | 打开交互式内核配置菜单 |
| `./build.sh savedefconfig` | 同步精简配置回 `arch/arm64/configs/alioth_defconfig` |
| `./build.sh clean` | 清理 `build/` 目录 |

也可以直接使用标准 Kbuild 命令编译：

```bash
make O=build/kernel ARCH=arm64 LLVM=1 LOCALVERSION= alioth_defconfig
make O=build/kernel ARCH=arm64 LLVM=1 LOCALVERSION= -j"$(nproc)" Image.gz modules qcom/sm8250-xiaomi-alioth.dtb
make O=build/kernel ARCH=arm64 LLVM=1 LOCALVERSION= INSTALL_MOD_PATH="$(pwd)/build/modules" INSTALL_MOD_STRIP=1 modules_install
```

## 打包 `boot.img` 与刷入

传入外部构建好的 `initrd.img` 打包（可通过 `--copy-to <dir>` 或环境变量 `FLASH_DIR` 复制输出，通过 `--cmdline` 覆盖启动参数）：

```bash
./build.sh bootimg --ramdisk /path/to/initrd.img
```

先使用 `fastboot boot` 临时启动验证：

```bash
fastboot boot build/boot/boot.img
```

确认启动正常后再固化刷入：

```bash
fastboot flash boot_a build/boot/boot.img
```

## 上游项目

本项目基于 Linux 7.2.2 内核：

https://www.kernel.org

## 鸣谢

本移植基于上游 Linux 及社区 SM8250 主线工作：

| 贡献者 / 项目 | 相关部分 |
|---|---|
| Vitalii Skorkin（`nikroks`） | `sm8250-xiaomi-alioth.dts`、`panel-samsung-ams667xx01`、`ft8756` |
| Teguh Sobirin、Caleb Connolly | `qcom_pm8150b_charger` |
| The Linux Foundation / Qualcomm | `qcom_fg`、SM8250 平台支持 |
| David Rhodes / Cirrus Logic | `cs35l41` 编解码器驱动 |

## 许可证

GNU General Public License v2.0（`GPL-2.0-only`）。

详情见 `COPYING`。

## 哔哩哔哩

个人主页：[Tech悠悠](https://space.bilibili.com/1934537611)
