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
- 提交：`fc7608f4e`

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

### 机型更名

- 根节点与声卡节点的 `model` 统一为 `Xiaomi Redmi K20 Pro/Premium Edition`
  （原为 Mi 9T Pro / Redmi K20 Pro）。
- 提交：`cc863e118`、`b8ce9738a`

## 构建

```sh
make -j$(nproc) ARCH=arm64 CROSS_COMPILE=aarch64-linux-gnu- \
	Image qcom/sm8150-xiaomi-raphael.dtb
```
