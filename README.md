# Linux for Xiaomi Redmi K20 Pro / K20 Pro Premium Edition

本仓库 `raphael-7.3.6` 分支：面向 Xiaomi Redmi K20 Pro / K20 Pro Premium Edition
（代号 raphael，Qualcomm SM8150）的 Linux 内核移植。通用内核说明见同目录下的
[README](README)。

## 本分支更新内容

### 显示：EA8076 面板驱动

- 新增 `ss,ea8076-global` 面板驱动（`drivers/gpu/drm/panel/panel-ss-ea8076-global.c`），
  并在 Kconfig/Makefile 中提供 `CONFIG_DRM_PANEL_SS_EA8076_GLOBAL`。
- 板级 DTS 修正 panel 节点属性名 `VDDIO-supply` → `vddio-supply`（大小写错误导致该路
  1.88V 供电从未被获取）。
- 修复：此前 DTS 已启用 mdss/dsi/phy 与 panel，但树内没有对应面板驱动，
  DPU/DSI 接管 bootloader 已点亮的显示流水线后会导致花屏。
- 时序与厂商对齐：垂直脉冲 27 行，帧长 2495 行，像素时钟 183.3 MHz
  （与面板 1.1 GHz 字节时钟一致）。
- 面板本身是命令模式，驱动默认仍走 video burst；板级 DTS 的 panel 节点加
  `qcom,cmd-mode;` 即可切到厂商的命令模式。
- 驱动位置：`drivers/gpu/drm/panel/panel-ss-ea8076-global.c`（Kconfig：
  `CONFIG_DRM_PANEL_SS_EA8076_GLOBAL`）。
- 提交：`fc7608f4e`、`493e31473`、`0862c073e`

### 基带：modem 与 IPAv4.1 数据通路

- IPA 驱动补齐 IPAv4.1 支持：新增 `ipa_data-v4.1.c`、`ipa_reg-v4.1.c`，
  注册 `qcom,sm8150-ipa` compatible（`ipa_main.c`/`ipa_reg.c`/`gsi_reg.c`）。
- `sm8150.dtsi` 新增 `ipa@1e40000` 节点（IPA/GSI 地址段、中断、clock、interconnect、
  SMMU、`qcom,gsi-loader="self"`），补 `smp2p-mpss` 下的 `ipa` / `ipa-in` 条目。
- modem `glink-edge` 增加 `IPCRTR` 通道，QRTR/QMI 端点才能出现，ModemManager
  与 `qmicli` 才能看到 modem。
- 板级 DTS 启用 `&ipa`，`firmware-name` 指向 `qcom/sm8150/xiaomi/raphael/ipa_fws.mbn`。
- 运行时需要两份从原厂固件提取的文件（`pil-squasher` 转换后放入
  `/lib/firmware/qcom/sm8150/xiaomi/raphael/`）：`modem.mbn`、`ipa_fws.mbn`。
- 提交：`92dc49caa`

### 无线：WCN3998 供电与固件

- `vdd-3.3-ch1` 由闲置的 `l10c` 改为 `l11c`（厂商树两路 3.3V 均接 `l11c`，
  `l10c` 无任何消费者）。
- Bluetooth 侧 `vddio` 由 0.752V 的 `l1a` 改为 1.8V 的 `l7a`；
  `firmware-name` 改为 `"crnv21.bin", "crbtfw21.tlv"`（`qca/` 前缀由 `btqca` 自动补）。
- 提交：`0d3645e32`
- 说明：WiFi 校准使用 `board-2.bin` 中
  `bus=snoc,qmi-board-id=ff,qmi-chip-id=30224,variant=Xiaomi_raphael` 条目，
  由 DTS 的 `qcom,calibration-variant` 选中。

### 传感器：AK09970 磁力计

- 新增 IIO 驱动：直读模式，`vdd` 供电 + `reset-gpios`（50µs 复位脉冲），DRDY 轮询，
  WIA 校验 `0x48/0xc0`，量程 1.1µT/LSB。
- 板级 DTS 启用 `&i2c4`（GPIO51/52），新增 `magnetometer@0xc`
  （`vdd-supply = <&vreg_l8c_1p8>`、`reset-gpios = <&tlmm 11 GPIO_ACTIVE_LOW>`）
  与 `akm_reset_default` 引脚状态。
- 加速度计/陀螺仪/光感/距离不在 AP 侧总线，由 SLPI 管理，SSC（传感器服务）链路尚未打通，
  因此本次只做磁力计。
- 驱动位置：`drivers/iio/magnetometer/ak09970.c`（Kconfig：`CONFIG_AK09970`）。
- 提交：`416d83f51`、`bec0ed758`

### 传感器：SLPI（加速度计 / 陀螺仪 / 光感 / 距离）

- 这几颗传感器挂在 SLPI（传感器低功耗岛）上，AP 侧没有任何 I2C/SPI 节点，厂商
  `raphael_defconfig` 也是 `CONFIG_SENSORS_SSC=y`、`CONFIG_BMI160_*` 明确关闭，
  因此内核侧只能把 SLPI 拉起来，数据要走 SSC。
- 打开 `&remoteproc_slpi`（`qcom,sm8150-slpi-pas`，`QCOM_Q6V5_PAS` 内建支持），
  固件路径 `qcom/sm8150/xiaomi/raphael/slpi.mbn`。
- SLPI 的 glink-edge 补上 `IPCRTR` 通道——SSC 的传感器服务通过 QRTR 暴露，
  缺这条通道用户态根本发现不了 SLPI 节点。
- 位置：`arch/arm64/boot/dts/qcom/sm8150.dtsi`（glink 通道）、
  `arch/arm64/boot/dts/qcom/sm8150-xiaomi-raphael.dts`（`&remoteproc_slpi`）。
- 仍需设备侧准备：由 `slpi.mdt` + `slpi.b*` 生成 `slpi.mbn`（`pil-squasher`），
  并放置 SSC 的 registry（`slpi*.jsn`）；用户态用 libssc（QRTR）读取，
  再交给 iio-sensor-proxy 做自动旋转。缺任何一项，内核侧只能看到 SLPI 启动成功。

### 相机：sensor 参数提取与 IMX586 驱动

- 新增解析器 `tools/camera/raphael/camsensor_v131.py`，用于解码 Android 10 的
  `com.qti.sensormodule.*.bin`（Parameter Parser V1.3.1，此前只有 V3.0.1 的解析器），
  输出与 `camsensor.py` 相同的 RWCTAB02 表格式。
- 提取出的四颗 sensor 数据：`tools/camera/raphael/{imx586,ov8856,s5k3l6,s5k3t2}.txt`
  与同名 `.tab`，含 ID、lane 分配、各分辨率模式、上电/下电时序、init 与模式寄存器表。
  汇总说明见 `tools/camera/raphael/SUMMARY.md`。
- 新增 IMX586 V4L2 子驱动：init 表 + 6 个分辨率（8000×6000 起）+ stream on/off +
  group hold、厂商上电时序，按面积就近选择模式。
  V6/V7 两路电源在固件中未命名，驱动里以可选 `v6`/`v7` supply 暴露，待对原理图确认。
- 驱动位置：`drivers/media/i2c/imx586.c`（Kconfig：`CONFIG_VIDEO_IMX586`）。
- 现状：sensor 驱动已可编译，但要真正出图还缺 SM8150 的 CAMSS 资源与 DTS 节点
  （SM8150 CAMSS 支持目前只存在于上游 v7.4 的补丁系列，尚未进入 7.3.6）。
- 提交：`19cb00023`、`7b7cc76d1`

### 机型更名

- 根节点与声卡节点的 `model` 统一为 `Xiaomi Redmi K20 Pro/Premium Edition`
  （原为 Mi 9T Pro / Redmi K20 Pro）。
- 提交：`cc863e118`、`b8ce9738a`

## 驱动与文件位置一览

| 功能 | 位置 | 相关提交 |
| --- | --- | --- |
| EA8076 面板 | `drivers/gpu/drm/panel/panel-ss-ea8076-global.c` | `fc7608f4e`、`493e31473` |
| IPA v4.1 | `drivers/net/ipa/{ipa_data-v4.1.c,ipa_reg-v4.1.c,ipa_main.c,ipa_reg.c,gsi_reg.c}` | `92dc49caa` |
| modem / QRTR | `arch/arm64/boot/dts/qcom/sm8150.dtsi`（glink `IPCRTR`）、板级 DTS `&ipa` | `92dc49caa` |
| WiFi / BT 供电与固件 | 仅设备树：`arch/arm64/boot/dts/qcom/sm8150-xiaomi-raphael.dts` | `0d3645e32` |
| AK09970 磁力计 | `drivers/iio/magnetometer/ak09970.c` | `416d83f51`、`bec0ed758` |
| SLPI / SSC（IMU、光感、距离） | `arch/arm64/boot/dts/qcom/sm8150.dtsi`、板级 DTS 的 `&remoteproc_slpi` | 本次提交 |
| 相机模块解析器与数据 | `tools/camera/raphael/`（`camsensor_v131.py`、`SUMMARY.md`、`*.txt`、`*.tab`） | `19cb00023` |
| IMX586 传感器 | `drivers/media/i2c/imx586.c` | `7b7cc76d1` |
| 机型更名 | 板级 DTS 根节点与 `&sound` 的 `model` | `cc863e118`、`b8ce9738a` |

## 构建

```sh
make -j$(nproc) ARCH=arm64 CROSS_COMPILE=aarch64-linux-gnu- \
	Image qcom/sm8150-xiaomi-raphael.dtb
```
